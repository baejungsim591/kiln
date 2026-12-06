// SPDX-License-Identifier: MIT
// kiln#166: a keen::ImpactProgram read back for the spell preview: its variables and initial data, its instructions, its
// native calls with their arguments, and the questions the preview asks of its control flow. The blob layout and the
// opcodes are tools/impact's (program.py, ops.py; docs/re/impact.md section 3), the same Kiln.Blocks writes. Pure.
using System.Buffers.Binary;

namespace Kiln;

/// <summary>One variable of a program (keen::ImpactVariable).</summary>
internal readonly record struct ImpactVar(uint Name, uint Config, uint Type, int Size, int Offset);

/// <summary>One native call: its pc, native hash, site and arguments in args[] order (a variable index, or -1 unconnected).</summary>
internal sealed record ImpactCall(int Pc, uint Native, uint Site, int[] Args, bool Shutdown);

internal sealed class ImpactProgramModel
{
    internal const uint FloatType = 0xe89f7410, BoolType = 0xc894953d, TimeType = 0xdfe4e404, DamageSetupType = 0x4af58ef7;
    // natives the preview reads (FNV-1a of the node name; tools/impact/data/natives.json)
    internal const uint ApplyDamage = 0xb04d0e7a, ApplyBuff = 0x91f30b26, SpawnEntity = 0x61b11b03, RandomValue = 0x92bf9f5b,
        AddValues = 0x53f7fdba, SubValues = 0xd367cdeb, MulValues = 0xc19163a7, DivValues = 0x67eed8fe,
        ClearConsecutiveHits = 0x5fdbd8ee, FilterConsecutiveHits = 0x6e453d91, ApplyChange = 0x798388df, RevertChange = 0xe41652a7,
        AddSkillLevel = 0xee3b6ad1, RevertAddSkillLevel = 0x1bed77df, GetParent = 0xb8329a37, GetRoot = 0xbf5ad13b, GetSelf = 0x01d09759,
        ChangeAttribute = 0x044e4187, SetAttribute = 0x93853d29;

    private static readonly Dictionary<uint, int> Argc = new()
    {
        [ApplyDamage] = 25, [ApplyBuff] = 5, [SpawnEntity] = 13, [RandomValue] = 1, [AddValues] = 4, [SubValues] = 4, [MulValues] = 4,
        [DivValues] = 4, [ClearConsecutiveHits] = 1, [FilterConsecutiveHits] = 3, [ApplyChange] = 7, [RevertChange] = 7,
        [AddSkillLevel] = 2, [RevertAddSkillLevel] = 2, [GetParent] = 1, [GetRoot] = 1, [GetSelf] = 1, [ChangeAttribute] = 6, [SetAttribute] = 3,
    };

    private const byte Br = 8, BrT = 9, BrF = 10, IConst = 11, IConst0 = 12, Ecall = 19, GStore = 24, Pop = 27, Rvm = 28, DSelf = 29, Halt = 30;
    // operand words per opcode (ops.py): 1 for BR BRT BRF ICONST LOAD GLOAD STORE GSTORE, 2 for COPY CALL ECALL
    private static int Operands(uint op) => op switch { 8 or 9 or 10 or 11 or 21 or 22 or 23 or 24 => 1, 16 or 18 or 19 => 2, _ => 0 };

    internal Guid Guid { get; }
    internal ImpactVar[] Vars { get; }
    internal byte[] Data { get; }
    internal IReadOnlyList<ImpactCall> Calls { get; }
    private readonly uint[] _code;
    private readonly List<(int Pc, uint Op, uint A)> _insns = new();
    private readonly Dictionary<int, int> _at = new();
    private readonly HashSet<int> _stored = new();
    private readonly Dictionary<int, ImpactCall?> _writers = new();  // a variable and the one call that writes it (null: several)

    private ImpactProgramModel(Guid guid, uint[] code, uint[] shutdown, ImpactVar[] vars, byte[] data)
    {
        Guid = guid;
        _code = code;
        Vars = vars;
        Data = data;
        var calls = new List<ImpactCall>();
        Walk(code, false, calls, true);
        Walk(shutdown, true, calls, false);
        Calls = calls;
        foreach (var c in calls)
            if (c.Args.Length > 0 && c.Args[0] >= 0 && Writes(c.Native))
                _writers[c.Args[0]] = _writers.ContainsKey(c.Args[0]) ? null : c;
    }

    private void Walk(uint[] words, bool shutdown, List<ImpactCall> calls, bool keep)
    {
        var list = new List<(int Pc, uint Op, uint A, uint B)>();
        for (var pc = 0; pc < words.Length;)
        {
            var op = words[pc];
            if (op is 0 or > 30) throw new InvalidDataException($"pc {pc}: unknown opcode {op}");
            var n = Operands(op);
            if (pc + n >= words.Length + (n == 0 ? 1 : 0)) throw new InvalidDataException($"pc {pc}: operands past the end");
            list.Add((pc, op, n > 0 ? words[pc + 1] : 0, n > 1 ? words[pc + 2] : 0));
            pc += 1 + n;
        }
        for (var i = 0; i < list.Count; i++)
        {
            var (pc, op, a, b) = list[i];
            if (keep) { _at[pc] = _insns.Count; _insns.Add((pc, op, a)); }
            if (op == GStore) _stored.Add((int)(a & 0xffff));
            if (op != Ecall) continue;
            if (!Argc.TryGetValue(a, out var argc)) { calls.Add(new ImpactCall(pc, a, b, [], shutdown)); continue; }
            // the compiler pushes a native's arguments right before its ECALL, last first: args[0] is the last push
            var args = new int[argc];
            var ok = i >= argc;
            for (var k = 0; ok && k < argc; k++)
            {
                var (_, pop, pa, _) = list[i - 1 - k];
                if (pop == IConst0) args[k] = -1;
                else if (pop == IConst && (pa & 0xffff0000) == 0xffff0000 && (pa & 0xffff) < Vars.Length) args[k] = (int)(pa & 0xffff);
                else ok = false;
            }
            calls.Add(new ImpactCall(pc, a, b, ok ? args : [], shutdown));
        }
    }

    /// <summary>The program blob (tools/impact program.py: a 64-byte root, BlobArrays of {s32 offset from the field, u32 count}).</summary>
    internal static ImpactProgramModel Decode(ReadOnlySpan<byte> b)
    {
        if (b.Length < 64) throw new InvalidDataException("shorter than an ImpactProgram");
        (int At, int N) Arr(ReadOnlySpan<byte> d, int o, int elem)
        {
            var rel = BinaryPrimitives.ReadInt32LittleEndian(d[o..]);
            var n = BinaryPrimitives.ReadUInt32LittleEndian(d[(o + 4)..]);
            if (n == 0) return (0, 0);
            var at = (long)o + rel;
            if (at < 0 || n > int.MaxValue / Math.Max(elem, 1) || at + (long)n * elem > d.Length) throw new InvalidDataException($"array at {o:x} lies outside");
            return ((int)at, (int)n);
        }
        uint[] Words(ReadOnlySpan<byte> d, int o)
        {
            var (at, n) = Arr(d, o, 4);
            var w = new uint[n];
            for (var i = 0; i < n; i++) w[i] = BinaryPrimitives.ReadUInt32LittleEndian(d[(at + 4 * i)..]);
            return w;
        }
        var (va, vn) = Arr(b, 0x28, 24);
        var vars = new ImpactVar[vn];
        for (var i = 0; i < vn; i++)
        {
            var e = b[(va + 24 * i)..];
            vars[i] = new ImpactVar(BinaryPrimitives.ReadUInt32LittleEndian(e), BinaryPrimitives.ReadUInt32LittleEndian(e[4..]),
                BinaryPrimitives.ReadUInt32LittleEndian(e[8..]), BinaryPrimitives.ReadUInt16LittleEndian(e[12..]), BinaryPrimitives.ReadUInt16LittleEndian(e[14..]));
        }
        var (da, dn) = Arr(b, 0x30, 1);
        var data = b.Slice(da, dn).ToArray();
        foreach (var v in vars)
            if (v.Offset + v.Size > data.Length) throw new InvalidDataException("a variable lies outside the data");
        return new ImpactProgramModel(new Guid(b.Slice(4, 16)), Words(b, 0x18), Words(b, 0x20), vars, data);
    }

    /// <summary>A variable's bytes when the instance starts: the bound config's value (the last binding wins), else its
    /// initial data. Null: written by the program (a native's output or a GSTORE), so not a start value.</summary>
    internal byte[]? Start(int v, IReadOnlyDictionary<uint, byte[]?> configs)
    {
        if (v < 0 || _writers.ContainsKey(v) || _stored.Contains(v)) return null;
        var x = Vars[v];
        if (x.Config != 0 && configs.TryGetValue(x.Config, out var bound)) return bound is { } b && b.Length >= x.Size ? b[..x.Size] : null;
        return Data.AsSpan(x.Offset, x.Size).ToArray();
    }

    /// <summary>True when the code section has a branch or an RVM (it is not one straight run).</summary>
    internal bool HasBranches => _insns.Any(i => i.Op is Br or BrT or BrF or Rvm);

    /// <summary>The first variable of type impact.DamageSetup: the one the game's damage writer (0x192250) fills with the used
    /// items' damage, whatever its config id (docs/re/abilities.md section 2); -1 when none.</summary>
    internal int FirstDamageVar => Array.FindIndex(Vars, v => v.Type == DamageSetupType);

    /// <summary>The call whose output (args[0]) is the variable, when exactly one call writes it and nothing stores to it.</summary>
    internal ImpactCall? WrittenBy(int v) => v >= 0 && !_stored.Contains(v) && _writers.TryGetValue(v, out var c) ? c : null;

    private static bool Writes(uint native) => native is RandomValue or AddValues or SubValues or MulValues or DivValues or SpawnEntity or GetParent or GetRoot or GetSelf;

    /// <summary>A float variable's range over the game's random value (randomValueNode: a 32-bit generator output times
    /// 2^-32, so 0 to 1), for expressions of start values, AddValues/SubValues/MulValues/DivValues (by the op variable:
    /// Add 0, Sub 1, Mul 2, Div 3) and at most one random value in which the random value is not a divisor: such an
    /// expression is linear in it, so its ends are its values at 0 and 1. Null: not such an expression.</summary>
    internal (float Min, float Max, bool Random)? FloatRange(int v, IReadOnlyDictionary<uint, byte[]?> configs)
    {
        float? Eval(int x, float u, int depth)
        {
            if (x < 0 || depth > 8 || Vars[x].Type != FloatType) return null;
            if (Start(x, configs) is { Length: 4 } s) return BitConverter.ToSingle(s);
            if (WrittenBy(x) is not { Args.Length: > 0 } c) return null;
            if (c.Native == RandomValue) return u;
            if (c.Native is not (AddValues or SubValues or MulValues or DivValues) || c.Args.Length < 4) return null;
            if (Start(c.Args[1], configs) is not { Length: >= 1 } op) return null;
            if (Eval(c.Args[2], u, depth + 1) is not { } a || Eval(c.Args[3], u, depth + 1) is not { } b) return null;
            return op[0] switch
            {
                0 => a + b,
                1 => a - b,
                2 => a * b,
                3 when Randoms(c.Args[3], 0) == 0 && b != 0 => a / b,
                _ => null,
            };
        }
        var n = Randoms(v, 0);
        if (n > 1 || Eval(v, 0f, 0) is not { } lo || Eval(v, 1f, 0) is not { } hi) return null;
        return (MathF.Min(lo, hi), MathF.Max(lo, hi), n == 1);
    }

    private int Randoms(int x, int depth)
    {
        if (depth > 8 || WrittenBy(x) is not { } c) return 0;
        return c.Native == RandomValue ? 1 : c.Args.Skip(2).Sum(a => Randoms(a, depth + 1));
    }

    // ---- control flow of the code section (the shutdown section runs once, at the end) ----

    private IEnumerable<int> Next(int i)
    {
        var (_, op, a) = _insns[i];
        if (op is Halt) yield break;
        if (op is Br or BrT or BrF)
        {
            if (_at.TryGetValue((int)a, out var t)) yield return t;
            if (op == Br) yield break;
        }
        if (i + 1 < _insns.Count) yield return i + 1;
    }

    /// <summary>Whether an instance can run <paramref name="call"/> again after one of its runs returned true (for
    /// applyDamage: pushed a hit), in the same simulation step or a later one: a path from the call's true edge back to it
    /// that does not take an RVM after a DSELF (after DSELF the entity is destroyed at the end of the step, so an RVM ends
    /// the path). A call whose result is not branched on is followed both ways. Null: the call is not in the code section.</summary>
    internal bool? Repeats(ImpactCall call)
    {
        if (call.Shutdown || !_at.TryGetValue(call.Pc, out var at)) return null;
        var start = new List<int>();
        if (at + 1 < _insns.Count)
        {
            var (_, op, a) = _insns[at + 1];
            if (op == BrT && _at.TryGetValue((int)a, out var t)) start.Add(t);
            else if (op == BrF) start.Add(at + 2);
            else start.AddRange(Next(at));
        }
        var seen = new HashSet<(int, bool)>();
        var work = new Stack<(int I, bool Dead)>();
        foreach (var s in start) work.Push((s, false));
        while (work.Count > 0)
        {
            var (i, dead) = work.Pop();
            if (i >= _insns.Count || !seen.Add((i, dead))) continue;
            if (i == at) return true;
            var op = _insns[i].Op;
            if (op == Rvm && dead) continue;
            if (op == DSelf) dead = true;
            foreach (var n in Next(i)) work.Push((n, dead));
        }
        return false;
    }

    /// <summary>Whether the call can run more than once per instance (a path from it back to itself).</summary>
    internal bool? OnCycle(ImpactCall call)
    {
        if (call.Shutdown || !_at.TryGetValue(call.Pc, out var at)) return null;
        var seen = new HashSet<(int, bool)>();
        var work = new Stack<(int, bool)>();
        foreach (var n in Next(at)) work.Push((n, false));
        while (work.Count > 0)
        {
            var (i, dead) = work.Pop();
            if (i >= _insns.Count || !seen.Add((i, dead))) continue;
            if (i == at) return true;
            var op = _insns[i].Op;
            if (op == Rvm && dead) continue;
            if (op == DSelf) dead = true;
            foreach (var n in Next(i)) work.Push((n, dead));
        }
        return false;
    }
}
