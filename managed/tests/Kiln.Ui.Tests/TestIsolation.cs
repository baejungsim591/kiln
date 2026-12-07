// SPDX-License-Identifier: MIT
// What the whole Kiln.Ui.Tests process owes each test: the tables Kiln.Ui read from a fake backend are read again, never
// carried over, and the icon cache loads on the asking thread. The tests share Kiln.Ui's process-wide state (see FakeUiTable.cs),
// and many of them fake kiln.ui with a table they free in Dispose without telling UiNative: the table stayed cached, and the
// next test that asked UiNative.T before it had reset it (a plain constructor, a default backend) read freed memory and
// called a slot of garbage: a segfault of the test host (exit code 139) every now and then, in a test that had done nothing
// wrong (GameHudTests.DisplayNamesAreNeverNull, through UiNative.ReadPopups). The same per-test reset keeps ThemeNative,
// WidgetsNative and PreviewNative from carrying a table (or its absence) from one test to the next.
using System.Reflection;
using System.Runtime.CompilerServices;
using Xunit.v3;

[assembly: Kiln.TestIsolation]

namespace Kiln;

internal static class TestIsolation
{
    /// <summary>ItemIcons loads on the asking thread for the whole process: its worker thread, once started by one test that drew
    /// an item icon, outlived it, took queued icons from the next test's own drain and called the seams that test had set.</summary>
    [ModuleInitializer]
    internal static void Start() => ItemIcons.Synchronous = true;

    /// <summary>Forgets every native table the tests' fakes can have handed out; the next use reads the current backend again.
    /// Overrides and the other test seams a test set up itself stay as they are.</summary>
    internal static void Between()
    {
        UiNative.ForgetTables();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        PreviewNative.ResetForTests();
    }
}

/// <summary>Runs <see cref="TestIsolation.Between"/> before and after every test of the assembly: before, so a table an earlier
/// class left cached is gone when this test's first read comes; after, so this test does not hand its own to the next.</summary>
[AttributeUsage(AttributeTargets.Assembly)]
public sealed class TestIsolationAttribute : BeforeAfterTestAttribute
{
    public override void Before(MethodInfo methodUnderTest, IXunitTest test) => TestIsolation.Between();

    public override void After(MethodInfo methodUnderTest, IXunitTest test) => TestIsolation.Between();
}
