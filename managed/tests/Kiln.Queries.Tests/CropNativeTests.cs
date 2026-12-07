// SPDX-License-Identifier: MIT
// The real crop adapter (KilnCropWorld, CropLayouts) over fake kiln.types and kiln.world tables. The type table has the game's
// names at invented, moved offsets, and the entity and template component stores deliberately differ: a number of the game's is
// never assumed, no game install is needed. (The test kit has no template-component fake and no DynamicUpgrade type.)
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using Kiln;
using Xunit;

namespace QueriesTests;

[CollectionDefinition("crop native tables", DisableParallelization = true)]
public sealed class CropNativeCollection;

[Collection("crop native tables")]
public sealed unsafe class CropNativeTests : IDisposable
{
    private sealed class TableBackend : IKilnBackend
    {
        public readonly Dictionary<string, nint> Tables = [];
        public string Version => "test";
        public bool IsTickThread => true;
        public bool HasFeature(string name) => false;
        public void Log(ulong owner, LogLevel level, string text) { }
        public nint Service(string name, uint minVersion) => Tables.GetValueOrDefault(name);
    }

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate uint CountFn();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate nint NameFn(NativeStr name);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate int InfoFn(nint type, nint output);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate int FieldFn(nint type, uint index, nint output);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate nint ComponentFn(uint entity, uint hash, nint size);

    private sealed record Meta(string Name, GameTypeKind Kind, int Size, (string Name, nint Type, int Offset)[] Fields);

    private static readonly EntityId Stage = new(11), Root = new(10);
    private readonly IKilnBackend _outer = Backend.Current;
    private readonly TableBackend _backend = new();
    private readonly List<nint> _memory = [];
    private readonly List<Delegate> _callbacks = [];
    private readonly Dictionary<nint, Meta> _types = [];
    private readonly Dictionary<(uint Entity, uint Hash), (nint Ptr, int Size)> _entity = [], _template = [];
    private readonly KilnCropWorld _world = new();
    private nint _u8, _u16, _u32;

    public CropNativeTests()
    {
        Backend.Current = _backend;
        Capabilities.Reset(); WorldNative.Reset(); WorldWrites.Reset(); WorldCapabilities.Reset();
        System.Runtime.CompilerServices.RuntimeHelpers.RunClassConstructor(typeof(World).TypeHandle);
        WorldNative.Reset(); WorldWrites.Reset(); WorldCapabilities.Reset();
        CropReads.Reset();
        _u8 = Type("test::u8", GameTypeKind.U8, 1);
        _u16 = Type("test::u16", GameTypeKind.U16, 2);
        _u32 = Type("test::u32", GameTypeKind.U32, 4);
        // the game's names at offsets of their own (not the game's): the adapter reads them by name
        Upgrade(levelAt: 8, levelType: _u32);
        Type("keen::ecs::DespawnLink", GameTypeKind.Struct, 12, fields: [("parentEntityId", _u32, 4), ("despawnOnDeath", _u8, 8)]);
        Type("keen::ecs::OwnerRelationship", GameTypeKind.Struct, 4, fields: [("ownerEntityId", _u32, 0)]);
        Type("keen::ecs::Growth", GameTypeKind.Struct, 24);
        var types = Alloc(sizeof(TypesNative.Table));
        Bind<TypesNative.Table>(types, "TypeCount", new CountFn(() => (uint)_types.Count));
        Bind<TypesNative.Table>(types, "TypeByName", new NameFn(n => _types.FirstOrDefault(t => t.Value.Name == n.ToString()).Key));
        Bind<TypesNative.Table>(types, "TypeInfo", new InfoFn(Info));
        Bind<TypesNative.Table>(types, "TypeField", new FieldFn(Field));
        _backend.Tables["kiln.types"] = types;
        var world = Alloc(sizeof(TemplateComponentTable));
        Bind<WorldNative.Table>(world, "Component", new ComponentFn((e, h, s) => Component(_entity, e, h, s)));
        Bind<TemplateComponentTable>(world, "TemplateComponent", new ComponentFn((e, h, s) => Component(_template, e, h, s)));
        _backend.Tables["kiln.world"] = world;
    }

    public void Dispose()
    {
        CropReads.Reset();
        KilnCropWorld.IsJoinedClient = _joinedBefore;
        WorldNative.Reset(); WorldWrites.Reset(); WorldCapabilities.Reset(); Capabilities.Reset(); Backend.Current = _outer;
        var cache = (Dictionary<nint, GameType>)typeof(GameTypes).GetField("Cache", BindingFlags.Static | BindingFlags.NonPublic)!.GetValue(null)!;
        foreach (var p in _types.Keys) cache.Remove(p);
        foreach (var p in _memory) Marshal.FreeHGlobal(p);
        GC.KeepAlive(_callbacks);
    }

    // taken when the test starts, not in a static initializer: that one runs at its first use, which is the first Dispose, and
    // would keep a test's "joined" answer for every test after it
    private readonly Func<bool> _joinedBefore = KilnCropWorld.IsJoinedClient;

    private void Upgrade(int levelAt, nint levelType, bool withLevel = true, bool withStage = true)
    {
        foreach (var old in _types.Where(t => t.Value.Name == "keen::ecs::DynamicUpgrade").Select(t => t.Key).ToList()) _types.Remove(old);
        var fields = new List<(string, nint, int)>();
        if (withStage) fields.Add(("entityId", _u32, 4));
        if (withLevel) fields.Add(("spawnedLevel", levelType, levelAt));
        Type("keen::ecs::DynamicUpgrade", GameTypeKind.Struct, 16, fields: [.. fields]);
        CropReads.Reset();
    }

    private void Drop(string name)
    {
        foreach (var old in _types.Where(t => t.Value.Name == name).Select(t => t.Key).ToList()) _types.Remove(old);
        CropReads.Reset();
    }

    private nint Alloc(int size)
    {
        var p = Marshal.AllocHGlobal(Math.Max(8, size)); _memory.Add(p);
        new Span<byte>((void*)p, Math.Max(8, size)).Clear();
        Marshal.WriteInt32(p, size);
        return p;
    }

    private void Bind<T>(nint table, string member, Delegate callback)
    {
        _callbacks.Add(callback);
        Marshal.WriteIntPtr(table, (int)Marshal.OffsetOf<T>(member), Marshal.GetFunctionPointerForDelegate(callback));
    }

    private nint Type(string name, GameTypeKind kind, int size, (string, nint, int)[]? fields = null)
    {
        var p = Alloc(8);
        var cache = (Dictionary<nint, GameType>)typeof(GameTypes).GetField("Cache", BindingFlags.Static | BindingFlags.NonPublic)!.GetValue(null)!;
        cache.Remove(p);  // another native-table fixture may have used this address before us
        _types[p] = new(name, kind, size, fields ?? []);
        return p;
    }

    private NativeStr Text(string text)
    {
        var bytes = Encoding.UTF8.GetBytes(text); var p = Alloc(bytes.Length);
        Marshal.Copy(bytes, 0, p, bytes.Length); return new() { Ptr = (byte*)p, Len = (nuint)bytes.Length };
    }

    private int Info(nint type, nint output)
    {
        if (!_types.TryGetValue(type, out var m)) return 2;
        var p = (TypesNative.TypeInfo*)output;
        p->Name = p->QualifiedName = Text(m.Name); p->TypeSize = (uint)m.Size; p->Kind = (byte)m.Kind;
        p->Hash = World.ComponentHash(m.Name); p->FieldCount = (uint)m.Fields.Length;
        p->Inner = null; return 0;
    }

    private int Field(nint type, uint index, nint output)
    {
        if (!_types.TryGetValue(type, out var m) || index >= m.Fields.Length) return 2;
        var f = m.Fields[index]; var p = (TypesNative.TypeField*)output;
        p->Name = Text(f.Name); p->Type = (void*)f.Type; p->Offset = (ulong)f.Offset; return 0;
    }

    private static nint Component(Dictionary<(uint, uint), (nint Ptr, int Size)> table, uint entity, uint hash, nint size)
    {
        var c = table.GetValueOrDefault((entity, hash)); *(uint*)size = (uint)c.Size; return c.Ptr;
    }

    private void Put(bool template, EntityId entity, string name, byte[] bytes)
    {
        var p = Alloc(bytes.Length); Marshal.Copy(bytes, 0, p, bytes.Length);
        (template ? _template : _entity)[(entity.Value, World.ComponentHash(name))] = (p, bytes.Length);
    }

    // a DynamicUpgrade at the moved offsets: the stage at 4, the level at 8 (four bytes unless the test says otherwise)
    private static byte[] Upgraded(uint stage, int level, int levelSize = 4)
    {
        var b = new byte[16];
        BitConverter.GetBytes(stage).CopyTo(b, 4);
        BitConverter.GetBytes(level).AsSpan(0, levelSize).CopyTo(b.AsSpan(8));
        return b;
    }

    // ---- the layout, by name ----

    [Fact]
    public void The_layout_is_found_by_name_at_the_offsets_the_type_table_gives()
    {
        var layout = CropLayouts.Layout;
        Assert.NotNull(layout);
        Assert.Equal(new CropLayout(Stage: 4, Level: 8, LevelSize: 4, Size: 16, DespawnParent: 4, Owner: 0), layout);
    }

    [Theory]
    [InlineData(1)]
    [InlineData(2)]
    [InlineData(4)]
    public void The_level_is_read_at_the_size_the_type_table_gives(int size)
    {
        Upgrade(levelAt: 8, levelType: size switch { 1 => _u8, 2 => _u16, _ => _u32 });
        Put(false, Root, "DynamicUpgrade", Upgraded(11, 5, size));
        var root = _world.ReadRoot(Root, out var unreadable);
        Assert.False(unreadable);
        Assert.Equal(new CropRoot(Stage, 5), root);
    }

    [Fact]
    public void A_moved_field_is_read_where_the_table_says_not_where_it_was_once()
    {
        Upgrade(levelAt: 12, levelType: _u32);
        var b = Upgraded(11, 0);
        BitConverter.GetBytes(6).CopyTo(b, 12);
        BitConverter.GetBytes(99).CopyTo(b, 8);  // the old place: not read
        Put(false, Root, "DynamicUpgrade", b);
        Assert.Equal(new CropRoot(Stage, 6), _world.ReadRoot(Root, out _));
    }

    [Fact]
    public void Missing_back_link_types_leave_the_layout_and_only_those_links_off()
    {
        Drop("keen::ecs::DespawnLink");
        Drop("keen::ecs::OwnerRelationship");
        var layout = CropLayouts.Layout;
        Assert.NotNull(layout);
        Assert.Equal((-1, -1, 4, 8), (layout.DespawnParent, layout.Owner, layout.Stage, layout.Level));
        Put(false, Stage, "DespawnLink", new byte[12]);
        Assert.Empty(_world.BackLinks(Stage));  // no offsets: the roots' own stage names (the index) decide
    }

    [Theory]
    [InlineData(true, false, "spawnedLevel")]
    [InlineData(false, true, "entityId")]
    public void A_required_field_the_build_does_not_have_leaves_no_layout_with_its_name_in_the_reason(bool withStage, bool withLevel, string missing)
    {
        Upgrade(levelAt: 8, levelType: _u32, withLevel: withLevel, withStage: withStage);
        Assert.Null(CropLayouts.Layout);
        Assert.Contains(missing, CropLayouts.Why);
        Assert.Contains("DynamicUpgrade", CropLayouts.Why);
    }

    [Fact]
    public void Without_the_type_there_is_no_layout()
    {
        Drop("keen::ecs::DynamicUpgrade");
        Assert.Null(CropLayouts.Layout);
        Assert.Contains("DynamicUpgrade", CropLayouts.Why);
    }

    [Fact]
    public void Without_the_Growth_type_there_is_no_layout_rather_than_every_crop_read_as_wild()
    {
        // kiln.world reads a template component only by a type kiln.types has: with no Growth type no root would be a crop
        Drop("keen::ecs::Growth");
        Assert.Null(CropLayouts.Layout);
        Assert.Contains("Growth", CropLayouts.Why);
        var off = _world.Unavailable();
        Assert.NotNull(off);
        Assert.Contains(off.Value.Reason, new[] { CapabilityReason.SymbolMissing, CapabilityReason.ServiceMissing, CapabilityReason.ServiceOlder });
    }

    [Fact]
    public void A_field_that_does_not_fit_its_type_is_no_layout_not_a_wild_read()
    {
        Upgrade(levelAt: 14, levelType: _u32);  // 14 + 4 is past the 16 bytes the type has
        Assert.Null(CropLayouts.Layout);
        Assert.Contains("spawnedLevel", CropLayouts.Why);
    }

    // ---- reads ----

    [Fact]
    public void A_root_with_no_upgrade_reads_as_none_and_a_short_one_as_unreadable()
    {
        Assert.Null(_world.ReadRoot(Root, out var unreadable));
        Assert.False(unreadable);
        Put(false, Root, "DynamicUpgrade", new byte[6]);  // the stage fits (4..8), the level (8..12) does not
        Assert.Null(_world.ReadRoot(Root, out unreadable));
        Assert.True(unreadable);
    }

    [Fact]
    public void Growth_is_read_from_the_template_store_not_the_entitys_own()
    {
        Put(true, Root, "Growth", new byte[40]);
        Put(false, new EntityId(12), "Growth", new byte[40]);  // an entity component of that name is not the template's
        Assert.True(_world.HasGrowth(Root));
        Assert.False(_world.HasGrowth(new EntityId(12)));
        Assert.False(_world.HasGrowth(Stage));
        Assert.False(_world.HasGrowth(EntityId.None));
    }

    [Fact]
    public void Each_back_link_source_is_read_from_the_stage()
    {
        var despawn = new byte[12]; BitConverter.GetBytes(10u).CopyTo(despawn, 4);
        var owner = new byte[4]; BitConverter.GetBytes(30u).CopyTo(owner, 0);
        Put(false, Stage, "DespawnLink", despawn);
        Assert.Equal([Root], _world.BackLinks(Stage));
        Put(false, Stage, "OwnerRelationship", owner);
        Assert.Equal([Root, new EntityId(30)], _world.BackLinks(Stage));
        BitConverter.GetBytes(10u).CopyTo(owner, 0);
        Put(false, Stage, "OwnerRelationship", owner);
        Assert.Equal([Root], _world.BackLinks(Stage));  // the same root twice is one
        Put(false, Stage, "DespawnLink", new byte[6]);  // too short for the parent field: ignored, not read past its end
        Assert.Equal([Root], _world.BackLinks(Stage));
        Assert.Empty(_world.BackLinks(new EntityId(77)));
        Assert.Empty(_world.BackLinks(EntityId.None));
    }

    [Fact]
    public void A_zero_back_link_is_no_link()
    {
        Put(false, Stage, "DespawnLink", new byte[12]);
        Put(false, Stage, "OwnerRelationship", new byte[4]);
        Assert.Empty(_world.BackLinks(Stage));
    }

    // ---- the row ----

    [Fact]
    public void A_game_joined_to_a_server_is_wrong_side_with_its_reason()
    {
        KilnCropWorld.IsJoinedClient = static () => true;
        var off = _world.Unavailable();
        Assert.NotNull(off);
        Assert.Equal((CapabilityReason.WrongSide, KilnCropWorld.JoinedText), (off.Value.Reason, off.Value.Text));
    }

    [Fact]
    public void Without_kiln_world_the_row_names_the_service()
    {
        _backend.Tables.Remove("kiln.world");
        WorldNative.Reset(); WorldWrites.Reset(); WorldCapabilities.Reset();
        var off = _world.Unavailable();
        Assert.NotNull(off);
        Assert.Equal(CapabilityReason.ServiceMissing, off.Value.Reason);
        Assert.Contains("kiln.world", off.Value.Text);
    }

    [Fact]
    public void The_crop_types_missing_turn_the_row_off_with_symbol_missing_when_the_services_are_there()
    {
        Drop("keen::ecs::DynamicUpgrade");
        var off = _world.Unavailable();
        Assert.NotNull(off);
        // the world's own rows decide first on a partial table; the layout's reason is the one that names the missing type
        Assert.Contains(off.Value.Reason, new[] { CapabilityReason.SymbolMissing, CapabilityReason.ServiceMissing, CapabilityReason.ServiceOlder });
        Assert.Null(CropLayouts.Layout);
        Assert.Contains("DynamicUpgrade", CropLayouts.Why);
    }
}
