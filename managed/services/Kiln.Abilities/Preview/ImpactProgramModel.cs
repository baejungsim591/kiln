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

/// <summary>How a call can run again on one instance (<see cref="ImpactProgramModel.Reruns"/>): in the same simulation step
/// (a loop with no RVM in it, such as one pass over a step's collision events) or in a later one (a path back that yields).</summary>
[Flags]
internal enum Rerun { None = 0, SameStep = 1, LaterStep = 2 }

internal sealed class ImpactProgramModel
{
    internal const uint FloatType = 0xe89f7410, BoolType = 0xc894953d, TimeType = 0xdfe4e404, DamageSetupType = 0x4af58ef7;
    // natives the preview reads (FNV-1a of the node name; tools/impact/data/natives.json)
    internal const uint ApplyDamage = 0xb04d0e7a, ApplyBuff = 0x91f30b26, SpawnEntity = 0x61b11b03, RandomValue = 0x92bf9f5b,
        AddValues = 0x53f7fdba, SubValues = 0xd367cdeb, MulValues = 0xc19163a7, DivValues = 0x67eed8fe,
        ClearConsecutiveHits = 0x5fdbd8ee, FilterConsecutiveHits = 0x6e453d91, ApplyChange = 0x798388df, RevertChange = 0xe41652a7,
        AddSkillLevel = 0xee3b6ad1, RevertAddSkillLevel = 0x1bed77df, GetParent = 0xb8329a37, GetRoot = 0xbf5ad13b, GetSelf = 0x01d09759,
        ChangeAttribute = 0x044e4187, SetAttribute = 0x93853d29, DestroyEntity = 0xc691c4da;

    // every native tools/impact knows (tools/impact/data/natives.json): its argument count and the arguments it writes (bit k:
    // args[k]; "dir" out or not proven), plus the attribute change's stored amount and sign (applyAttributeValue and its revert,
    // args 2 and 3) and changeAttributeValue's scratch (2), which the game writes though the survey lists them as inputs
    // (out/spell-preview-166/RE.md section 6). SpellPreviewTests checks it against natives.json.
    internal static readonly Dictionary<uint, (int Argc, uint Writes)> NativeTable = new()
    {
        [0x01d09759] = (1, 0x1), [0x0294c6df] = (3, 0x0), [0x044e4187] = (6, 0x4), [0x0afc5954] = (2, 0x0), [0x0d3c48b1] = (2, 0x1),
        [0x0f150d49] = (2, 0x0), [0x19143416] = (6, 0x3), [0x194ae077] = (1, 0x1), [0x1b467fe0] = (8, 0x1f), [0x1bed77df] = (2, 0x0),
        [0x1c9ae6cf] = (4, 0x1), [0x1f5adf94] = (3, 0x1), [0x22a62ea4] = (5, 0x3), [0x236b6555] = (1, 0x0), [0x265d26d5] = (2, 0x0),
        [0x283aba15] = (1, 0x0), [0x2d3e3e5f] = (3, 0x0), [0x31fb9991] = (3, 0x0), [0x39ee6f5d] = (1, 0x0), [0x3e1c0b5d] = (5, 0x3),
        [0x42c15437] = (2, 0x0), [0x44396293] = (2, 0x0), [0x45dbf538] = (2, 0x1), [0x4adde30c] = (3, 0x7), [0x4b131213] = (2, 0x0),
        [0x52de54cc] = (0, 0x0), [0x530b5054] = (2, 0x0), [0x53f7fdba] = (4, 0x1), [0x55d4c71d] = (5, 0x1), [0x59edd145] = (6, 0x1),
        [0x5fdbd8ee] = (1, 0x0), [0x61946152] = (4, 0x1), [0x61b11b03] = (13, 0x1), [0x63b0d4c7] = (1, 0x1), [0x640f8053] = (1, 0x0),
        [0x67eed8fe] = (4, 0x1), [0x69190348] = (3, 0x0), [0x695e7565] = (3, 0x0), [0x6b4da871] = (5, 0x0), [0x6e453d91] = (3, 0x1),
        [0x72fdd0f5] = (25, 0x3ffadf), [0x78244a69] = (1, 0x1), [0x798388df] = (7, 0xc), [0x79b5a97b] = (2, 0x0), [0x79fb429b] = (2, 0x1),
        [0x7f11f072] = (4, 0x1), [0x7fca1b56] = (1, 0x0), [0x8469973d] = (1, 0x1), [0x84891ee2] = (3, 0x0), [0x866dfbeb] = (6, 0x9),
        [0x90cf9818] = (5, 0x1), [0x9127757a] = (0, 0x0), [0x91f30b26] = (5, 0x0), [0x92bf9f5b] = (1, 0x1), [0x93853d29] = (3, 0x0),
        [0x93e40aa9] = (6, 0x3), [0x947a6bd5] = (14, 0x1), [0x9866d55a] = (2, 0x0), [0x9870a3b4] = (3, 0x3), [0x9aabd181] = (9, 0x0),
        [0x9dcb0a66] = (1, 0x0), [0x9f34f4ea] = (25, 0x3ffadf), [0xa0209dda] = (1, 0x1), [0xa18f5959] = (3, 0x3), [0xa385dcb9] = (3, 0x1),
        [0xa5e145f8] = (4, 0x1), [0xa5ff238b] = (3, 0x1), [0xa8787e70] = (5, 0x3), [0xac31b17d] = (2, 0x3), [0xad415283] = (8, 0x0),
        [0xaf655170] = (2, 0x1), [0xb04d0e7a] = (25, 0x1), [0xb67b054f] = (2, 0x0), [0xb8329a37] = (1, 0x1), [0xbb6e8623] = (5, 0x1),
        [0xbd6aa1d0] = (5, 0x1), [0xbe0e869d] = (2, 0x0), [0xbe4ece89] = (4, 0x1), [0xbf5ad13b] = (1, 0x1), [0xc19163a7] = (4, 0x1),
        [0xc24cb9bb] = (1, 0x1), [0xc5453cfb] = (5, 0x3), [0xc691c4da] = (1, 0x0), [0xca687904] = (3, 0x1), [0xcf3810a6] = (1, 0x0),
        [0xd0a532b0] = (11, 0xbf), [0xd2d5826e] = (1, 0x1), [0xd367cdeb] = (4, 0x1), [0xd471249f] = (2, 0x0), [0xd6bb2b78] = (4, 0x1),
        [0xd8e52c57] = (2, 0x1), [0xda5e432a] = (11, 0x7f), [0xdb35d7c9] = (3, 0x1), [0xdb41ca5b] = (1, 0x0), [0xdb4bf324] = (4, 0x1),
        [0xe27c52c3] = (1, 0x1), [0xe41652a7] = (7, 0xc), [0xe56d6397] = (1, 0x1), [0xe7397efa] = (1, 0x1), [0xe8573fe7] = (2, 0x3),
        [0xe8912af0] = (2, 0x1), [0xec2558de] = (1, 0x0), [0xee3b6ad1] = (2, 0x0), [0xf39c6af3] = (2, 0x1), [0xf52a5619] = (4, 0x1),
        [0xf56c44f1] = (5, 0x1), [0xf976c136] = (2, 0x3),
    };

    private const byte Br = 8, BrT = 9, BrF = 10, IConst = 11, IConst0 = 12, IConst1 = 13, Copy = 16, CallOp = 18, Ecall = 19, Ret = 20, Load = 21,
        GLoad = 22, Store = 23, GStore = 24, Pop = 27, Rvm = 28, DSelf = 29, Halt = 30;
    // operand words per opcode (ops.py): 1 for BR BRT BRF ICONST LOAD GLOAD STORE GSTORE, 2 for COPY CALL ECALL
    private static int Operands(uint op) => op switch { 8 or 9 or 10 or 11 or 21 or 22 or 23 or 24 => 1, 16 or 18 or 19 => 2, _ => 0 };

    internal Guid Guid { get; }
    internal ImpactVar[] Vars { get; }
    internal byte[] Data { get; }
    internal IReadOnlyList<ImpactCall> Calls { get; }
    private readonly uint[] _code;
    private readonly List<(int Pc, uint Op, uint A)> _insns = new();
    private readonly Dictionary<int, int> _at = new();
    private readonly int[] _writes;                                  // per variable: the writes of it (native outputs, GSTORE, COPY)
    private int[] _touched = [];                                     // per variable: the writes of it or of a variable sharing its bytes
    private bool _allWritten;                                        // a native that writes took arguments that are not plain variables
    private readonly Dictionary<int, ImpactCall> _writers = new();   // a variable and the call of a listed native (Writes) whose args[0] it is
    private readonly HashSet<int> _targets = new();                  // the instructions a branch jumps to

    private ImpactProgramModel(Guid guid, uint[] code, uint[] shutdown, ImpactVar[] vars, byte[] data)
    {
        Guid = guid;
        _code = code;
        Vars = vars;
        Data = data;
        _writes = new int[vars.Length];
        var calls = new List<ImpactCall>();
        Walk(code, false, calls, true);
        Walk(shutdown, true, calls, false);
        Calls = calls;
        foreach (var (_, op, a) in _insns)
            if (op is Br or BrT or BrF && _at.TryGetValue((int)a, out var t)) _targets.Add(t);
        foreach (var c in calls)
            if (c.Args.Length > 0 && c.Args[0] >= 0 && Writes(c.Native))
                _writers[c.Args[0]] = c;
        // a write of a variable changes every variable sharing its bytes (an alias such as $Damage1.Healing::value of $Damage1::value)
        _touched = new int[vars.Length];
        for (var i = 0; i < vars.Length; i++)
            for (var j = 0; j < vars.Length; j++)
                if (_writes[j] > 0 && (i == j || vars[i].Size > 0 && vars[j].Size > 0 && vars[i].Offset < vars[j].Offset + vars[j].Size && vars[j].Offset < vars[i].Offset + vars[i].Size))
                    _touched[i] += _writes[j];
    }

    private void Write(int v)
    {
        if (v >= 0 && v < _writes.Length) _writes[v]++;
    }

    private int? Handle(uint op, uint a) => op == IConst && (a & 0xffff0000) == 0xffff0000 && (a & 0xffff) < Vars.Length ? (int)(a & 0xffff) : null;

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
            // an ECALL's operands are its site id and then the native's hash (docs/re/impact.md section 4: "ECALL site, hash"; the
            // order Kiln.Blocks writes); the instruction list keeps the hash as the operand
            var native = b;
            var site = a;
            if (keep) { _at[pc] = _insns.Count; _insns.Add((pc, op, op == Ecall ? native : a)); }
            if (op == GStore) Write((int)(a & 0xffff));
            if (op == Copy) Write(Array.FindIndex(Vars, v => v.Name == b));  // the first variable with the destination's name
            if (op is CallOp or Ret or Load or Store) Opaque = true;
            if (op != Ecall) continue;
            if (!NativeTable.TryGetValue(native, out var n))
            {
                // a native tools/impact does not know: any variable pushed right before it may be one it writes
                for (var k = i - 1; k >= 0 && list[k].Op is IConst or IConst0 or IConst1 or GLoad; k--)
                    if (Handle(list[k].Op, list[k].A) is { } h) Write(h);
                calls.Add(new ImpactCall(pc, native, site, [], shutdown));
                continue;
            }
            // the compiler pushes a native's arguments right before its ECALL, last first: args[0] is the last push
            var args = new int[n.Argc];
            var ok = i >= n.Argc;
            for (var k = 0; ok && k < n.Argc; k++)
            {
                var (_, pop, pa, _) = list[i - 1 - k];
                if (pop == IConst0) args[k] = -1;
                else if (Handle(pop, pa) is { } h) args[k] = h;
                else ok = false;
            }
            if (!ok && n.Writes != 0) _allWritten = true;
            for (var k = 0; ok && k < n.Argc; k++)
                if ((n.Writes >> k & 1) != 0) Write(args[k]);
            calls.Add(new ImpactCall(pc, native, site, ok ? args : [], shutdown));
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
    /// initial data. Null: written by the program (a native's output, a GSTORE or a COPY, of it or of a variable sharing its
    /// bytes), so not a start value.</summary>
    internal byte[]? Start(int v, IReadOnlyDictionary<uint, byte[]?> configs)
    {
        if (v < 0 || v >= Vars.Length || Written(v)) return null;
        var x = Vars[v];
        if (x.Config != 0 && configs.TryGetValue(x.Config, out var bound)) return bound is { } b && b.Length >= x.Size ? b[..x.Size] : null;
        return Data.AsSpan(x.Offset, x.Size).ToArray();
    }

    /// <summary>Whether the program can change the variable (or a variable sharing its bytes) as it runs.</summary>
    internal bool Written(int v) => _allWritten || v >= 0 && v < _touched.Length && _touched[v] > 0;

    /// <summary>True when the program uses the frame opcodes (CALL, RET, LOAD, STORE; no vanilla program does), whose
    /// control flow Kiln does not follow.</summary>
    internal bool Opaque { get; private set; }

    /// <summary>True when the code section has a branch or an RVM (it is not one straight run), or its control flow is not followed.</summary>
    internal bool HasBranches => Opaque || _insns.Any(i => i.Op is Br or BrT or BrF or Rvm);

    /// <summary>The first variable of type impact.DamageSetup: the one the game's damage writer (0x192250) fills with the used
    /// items' damage, whatever its config id (docs/re/abilities.md section 2); -1 when none.</summary>
    internal int FirstDamageVar => Array.FindIndex(Vars, v => v.Type == DamageSetupType);

    /// <summary>The call whose output (args[0]) is the variable, when that is the only write of it and of the variables sharing its bytes.</summary>
    internal ImpactCall? WrittenBy(int v) => !_allWritten && v >= 0 && v < _touched.Length && _touched[v] == 1 && _writers.TryGetValue(v, out var c) ? c : null;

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

    // what a BRT or BRF at instruction i branches on, when the neutral target (CombatPreview.NeutralTarget) and the bound configs
    // decide it: the target does not block (the wasBlocked output of applyDamage is false), and a bool variable the program never
    // writes holds its start value. Null: not decided; in particular a hasFaction check is not (a target may or may not be in the
    // mask: a Lightburst target in the Fogger mask takes another site, a Lightning Ball needs an enemy). A branch other paths jump
    // to is not read this way (what is on the stack there may differ by path).
    private bool? Condition(int i, IReadOnlyDictionary<uint, byte[]?> configs)
    {
        if (i == 0 || _targets.Contains(i)) return null;
        var (_, op, a) = _insns[i - 1];
        if (op != GLoad) return null;
        var v = (int)(a & 0xffff);
        if (v < 0 || v >= Vars.Length || Vars[v].Type != BoolType) return null;
        if (!Written(v)) return Start(v, configs) is { Length: >= 1 } b ? b[0] != 0 : null;
        // written only as applyDamage's wasBlocked output: the neutral target does not block
        return !_allWritten && _touched[v] > 0 && Calls.Count(c => c.Native == ApplyDamage && c.Args.Length > 0 && c.Args[0] == v) == _touched[v] ? false : null;
    }

    // the instructions that can follow instruction i for the neutral target
    private IEnumerable<int> Next(int i, IReadOnlyDictionary<uint, byte[]?>? configs)
    {
        var (_, op, a) = _insns[i];
        if (op is Halt) yield break;
        if (op is Br or BrT or BrF)
        {
            var cond = op == Br || configs is null ? null : Condition(i, configs);
            var taken = op == Br || cond is null || (op == BrT) == cond;
            var falls = op != Br && (cond is null || (op == BrT) != cond);
            if (taken && _at.TryGetValue((int)a, out var t)) yield return t;
            if (falls && i + 1 < _insns.Count) yield return i + 1;
            yield break;
        }
        if (i + 1 < _insns.Count) yield return i + 1;
    }

    /// <summary>Whether the call can run at all for the neutral target: a path from the start of the code that takes the branches
    /// the neutral target and the configs decide (not blocked, a constant bool). <paramref name="configs"/> null: no
    /// branch is decided (the program's structure alone, for a question that is not about the neutral target). Null result: not
    /// followed (the call is not in the code section, or <see cref="Opaque"/>).</summary>
    internal bool? Reachable(ImpactCall call, IReadOnlyDictionary<uint, byte[]?>? configs)
    {
        if (Opaque || call.Shutdown || !_at.TryGetValue(call.Pc, out var at)) return null;
        var seen = new HashSet<int>();
        var work = new Stack<int>();
        if (_insns.Count > 0) work.Push(0);
        while (work.Count > 0)
        {
            var i = work.Pop();
            if (!seen.Add(i)) continue;
            if (i == at) return true;
            foreach (var n in Next(i, configs)) work.Push(n);
        }
        return false;
    }

    /// <summary>How the call can run again on one instance, after one of its runs returned true (for applyDamage: pushed a
    /// hit), for the neutral target: a path from the call's true edge back to it. <see cref="Rerun.SameStep"/>: a path with no
    /// RVM on it (a loop over a step's collision events); <see cref="Rerun.LaterStep"/>: a path through an RVM or a native that
    /// can wait (<see cref="MayWait"/>), that is a later step. After a DSELF the entity is destroyed at the end of the step, so
    /// an RVM ends the path. A call whose result
    /// is not branched on is followed both ways. Null: the call is not in the code section, or the program's control flow is
    /// not followed (<see cref="Opaque"/>).</summary>
    internal Rerun? Reruns(ImpactCall call, IReadOnlyDictionary<uint, byte[]?>? configs) => Cycle(call, call, configs, true);

    /// <summary>How the call <paramref name="to"/> can run after a run of <paramref name="from"/> that returned true, on one
    /// instance, for the neutral target: the steps of <see cref="Reruns"/> for a path from one call to another (two calls that
    /// land the same hit are one hit only when neither runs in a later step than the other). Null: not followed.</summary>
    internal Rerun? Follows(ImpactCall from, ImpactCall to, IReadOnlyDictionary<uint, byte[]?>? configs) => Cycle(from, to, configs, true);

    /// <summary>Whether the call can run more than once per instance (a path from it back to itself), for the neutral
    /// target. Null: not followed.</summary>
    internal bool? OnCycle(ImpactCall call, IReadOnlyDictionary<uint, byte[]?>? configs) => Cycle(call, call, configs, false) is { } r ? r != Rerun.None : null;

    // a native that can make its instance wait for a later step: one that suspends (its ECALL runs again in the next step;
    // destroyEntity is the only one natives.json marks), or one tools/impact does not know (a Kiln or mod native, whose
    // answer may come a step later)
    private static bool MayWait(uint native) => native == DestroyEntity || !NativeTable.ContainsKey(native);

    private Rerun? Cycle(ImpactCall call, ImpactCall target, IReadOnlyDictionary<uint, byte[]?>? configs, bool afterTrueEdge)
    {
        if (Opaque || call.Shutdown || target.Shutdown || !_at.TryGetValue(call.Pc, out var at) || !_at.TryGetValue(target.Pc, out var to)) return null;
        var start = new List<int>();
        if (at + 1 < _insns.Count)
        {
            var (_, op, a) = _insns[at + 1];
            if (afterTrueEdge && op == BrT && _at.TryGetValue((int)a, out var t)) start.Add(t);
            else if (afterTrueEdge && op == BrF) start.Add(at + 2);
            else start.AddRange(Next(at, configs));
        }
        var found = Rerun.None;
        var seen = new HashSet<(int, bool, bool)>();
        var work = new Stack<(int I, bool Yielded, bool Dead)>();
        foreach (var s in start) work.Push((s, false, false));
        while (work.Count > 0)
        {
            var (i, yielded, dead) = work.Pop();
            if (i >= _insns.Count || !seen.Add((i, yielded, dead))) continue;
            if (i == to)
            {
                found |= yielded ? Rerun.LaterStep : Rerun.SameStep;
                continue;
            }
            var (_, op, a) = _insns[i];
            if (op == Rvm)
            {
                if (dead) continue;
                yielded = true;
            }
            if (op == DSelf) dead = true;
            // a native that waits ends the step there, and the path goes on in a later one (after a DSELF the instance ends with the step)
            var waits = op == Ecall && !yielded && !dead && MayWait(a);
            foreach (var n in Next(i, configs))
            {
                work.Push((n, yielded, dead));
                if (waits) work.Push((n, true, dead));
            }
        }
        return found;
    }
}
