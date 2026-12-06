// SPDX-License-Identifier: MIT
using Xunit;

#pragma warning disable KILNX033

namespace Kiln;

[Collection("game names")]
public sealed class GameItemCatalogTests : IDisposable
{
    private const uint Potion = 3087876;

    public GameItemCatalogTests()
    {
        GameItemCatalog.ResetForTests();
        GameNames.ResetForTests();
        GameItemTexts.ResetForTests();
        GameTextStore.ResetForTests();
        GameNames.LanguageOverride = () => "en-us";
        GameItemCatalog.Synchronous = true;
        GameItemCatalog.IdsOverride = () => (new uint[] { Potion }, Array.Empty<uint>());
    }

    public void Dispose()
    {
        GameItemCatalog.ResetForTests();
        GameNames.ResetForTests();
        GameItemTexts.ResetForTests();
        GameTextStore.ResetForTests();
    }

    [Fact]
    public async Task AFailedTextReadDoesNotFreezeTheFallbackNames()
    {
        var source = new ScriptedTexts();
        GameTextStore.UseSource(source);
        GameItemTexts.Override = _ => new ItemTextTags(1, 0, 0, 0);
        Assert.Null((await GameTextStore.LoadAsync("en-us", TestContext.Current.CancellationToken)).Texts);
        Assert.Equal("Superior Mana Potion", Assert.Single(GameItemCatalog.All).DisplayName);
        var before = GameItemCatalog.Revision;
        source.Tables["en-us"] = new Dictionary<uint, string> { [1] = "Localized potion" };
        Assert.NotNull((await GameTextStore.LoadAsync("en-us", TestContext.Current.CancellationToken)).Texts);
        Assert.Equal("Localized potion", Assert.Single(GameItemCatalog.All).DisplayName);
        Assert.True(GameItemCatalog.Revision > before);
    }

    [Fact]
    public async Task UnavailableTextsThatBecomeAvailableStillRefreshTheCatalog()
    {
        var source = new ScriptedTexts { Why = "game data is not ready" };
        GameTextStore.UseSource(source);
        Assert.Single(GameItemCatalog.All);
        var before = GameItemCatalog.Revision;
        source.Why = null;
        source.Tables["en-us"] = [];
        // Start the real text-store read and wait outside any render callback.
        await GameTextStore.LoadAsync("en-us", TestContext.Current.CancellationToken);
        Assert.True(GameItemCatalog.Revision > before);
    }

    [Fact]
    public void TheCatalogCanBeAskedAgainAfterTheGameDataArrives()
    {
        GameItemCatalog.IdsOverride = () => null;
        Assert.False(GameItemCatalog.Ready);
        Assert.Empty(GameItemCatalog.All);
        GameItemCatalog.IdsOverride = () => (new uint[] { Potion }, Array.Empty<uint>());
        Assert.True(GameItemCatalog.Ready);
        Assert.Equal(Potion, Assert.Single(GameItemCatalog.All).Id.Value);
    }

    [Fact]
    public async Task ConcurrentReadersDoNotWaitForTheBuildOrSeePartialLists()
    {
        using var release = new ManualResetEventSlim();
        var started = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var calls = 0;
        GameItemCatalog.Synchronous = false;
        GameItemCatalog.TextsInOverride = () => true;
        GameItemTexts.Override = _ => default(ItemTextTags);
        GameItemCatalog.IdsOverride = () =>
        {
            Interlocked.Increment(ref calls);
            started.TrySetResult();
            if (!release.Wait(TimeSpan.FromSeconds(10))) throw new TimeoutException();
            return (new uint[] { Potion }, Array.Empty<uint>());
        };
        try
        {
            Assert.False(GameItemCatalog.Ready);
            await started.Task.WaitAsync(TimeSpan.FromSeconds(10), TestContext.Current.CancellationToken);
            await Task.WhenAll(Enumerable.Range(0, 32).Select(_ => Task.Run(() =>
            {
                Assert.False(GameItemCatalog.Ready);
                Assert.Empty(GameItemCatalog.All);
            }, TestContext.Current.CancellationToken)));
            Assert.Equal(1, Volatile.Read(ref calls));
        }
        finally { release.Set(); }
        var deadline = DateTime.UtcNow.AddSeconds(10);
        while (!GameItemCatalog.Ready && DateTime.UtcNow < deadline)
            await Task.Delay(1, TestContext.Current.CancellationToken);
        Assert.True(GameItemCatalog.Ready);
        Assert.Equal(Potion, Assert.Single(GameItemCatalog.All).Id.Value);
        Assert.Equal(1, Volatile.Read(ref calls));
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    public void DisplayNameIsNeverNullOrEmptyEvenAfterARecordCopy(string? name)
    {
        var entry = new GameItemEntry(new ItemId(Potion), name!, null, null, "Consumable_Potion", false);
        Assert.False(string.IsNullOrEmpty(entry.DisplayName));
        var copy = entry with { DisplayName = name! };
        Assert.False(string.IsNullOrEmpty(copy.DisplayName));
    }
}
