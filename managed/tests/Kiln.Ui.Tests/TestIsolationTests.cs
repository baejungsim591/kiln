// SPDX-License-Identifier: MIT
// What the Kiln.Ui.Tests process owes every test: no table pointer a finished test freed is still cached for the next one, and
// no icon worker thread runs beside the tests. Two seams here once did the opposite and crashed the test host now and then
// (a segfault, exit code 139, in whichever test read the stale table next: GameHudTests.DisplayNamesAreNeverNull through
// UiNative.ReadPopups, ConfirmTests through UiKeyDispatch) and made the icon-cache tests fail one run in three.
using System.Reflection;
using Xunit;

namespace Kiln.TestIsolationTests;

[Collection(FakeUi.UiSerial.Name)]
public sealed unsafe class TestIsolationTests : IDisposable
{
    private readonly IKilnBackend _previous = Backend.Current;

    public void Dispose()
    {
        Backend.Current = _previous;
        UiNative.ResetForTests();
        FakeUi.FakeUiTable.Free();
        ItemIcons.ResetForTests();
    }

    // What every class that fakes kiln.ui does at the end: its Dispose frees the table. Most of them do not reset UiNative (a
    // cache it filled while the test ran), so the freed table stayed cached: the next test that asked UiNative.T before it had
    // reset it (a class with a plain constructor, a default backend) read freed memory.
    [Fact]
    public void FreeingTheFakeTableLeavesNoCachedPointerToIt()
    {
        FakeUi.FakeUiTable.Install();
        Backend.Current = new FakeUi.FakeUiTable.Backend();
        UiNative.ResetForTests();
        Assert.True(UiNative.T != null);          // the cache holds the fake table now
        Assert.True(UiNative.T4 != null);
        FakeUi.FakeUiTable.Free();                // a test's Dispose, without UiNative.ResetForTests
        Backend.Current = _previous;
        Assert.True(UiNative.T == null);
        Assert.True(UiNative.T4 == null);
    }

    // The same, as the whole test process puts it between two tests (the assembly's TestIsolation attribute).
    [Fact]
    public void BetweenTwoTestsNoKilnUiTableStaysCached()
    {
        FakeUi.FakeUiTable.Install();
        Backend.Current = new FakeUi.FakeUiTable.Backend();
        UiNative.ResetForTests();
        Assert.True(UiNative.T != null);
        Assert.True(UiNative.T3 != null);
        TestIsolation.Between();
        Backend.Current = _previous;
        Assert.True(UiNative.T == null);
        Assert.True(UiNative.T3 == null);
    }

    // ItemIcons loads on a worker thread of its own that lives as long as the process once any test drew an item icon without
    // asking for the synchronous path. It then drained the queue beside the tests that load on their own thread (a test found
    // nothing decoded yet, 514 overlay images at once) and called whatever seams the test in progress had set.
    [Fact]
    public void ItemIconsNeverStartTheirWorkerInTheTests()
    {
        Backend.Current = new FakeUi.FakeUiTable.Backend();  // keeps the icon cache's debug note out of the test output
        ItemIcons.ResetForTests();
        Assert.True(ItemIcons.Synchronous);
        ItemIcons.GameItem = _ => Guid.Empty;
        ItemIcons.Decode = (_, _) => null;
        ItemIcons.Session = () => 1;
        ItemIcons.Defined = _ => null;
        ItemIcons.Handle(new ItemId(5), 64, out _, out _);
        Assert.Null(typeof(ItemIcons).GetField("_worker", BindingFlags.NonPublic | BindingFlags.Static)!.GetValue(null));
    }
}
