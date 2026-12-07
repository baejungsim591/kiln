// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.Contract.Tests;

/// <summary>null-item: a client's report of the items it lacks (kiln:content message 3), on the wire.</summary>
public sealed class ContentSyncMissingWireTests
{
    private static ContentSync.MissingItemsMsg RoundTrip(ContentSync.MissingItemsMsg m)
    {
        var w = new NetWriter();
        m.Encode(w);
        var r = new NetReader(w.ToArray());
        return ContentSync.MissingItemsMsg.Decode(ref r);
    }

    [Fact]
    public void The_report_reads_back()
    {
        var m = RoundTrip(new ContentSync.MissingItemsMsg(ContentSync.MissingItemsMsg.FlagAnswering, 0x81ff0037, [5u, 0x0badf00du, 0xd115f667u]));
        Assert.Equal(ContentSync.MissingItemsMsg.FlagAnswering, m.Flags);
        Assert.Equal(0x81ff0037u, m.StateId);
        Assert.Equal(new uint[] { 5, 0x0badf00d, 0xd115f667 }, m.Ids);
        Assert.Empty(RoundTrip(new ContentSync.MissingItemsMsg(0, 1, [])).Ids);
    }

    [Fact]
    public void A_report_of_2048_ids_is_the_most_and_fits_the_channels_message_size()
    {
        var ids = Enumerable.Range(1, ContentSync.MissingItemsMsg.MaxMissing).Select(i => (uint)i * 3).ToArray();
        var w = new NetWriter();
        new ContentSync.MissingItemsMsg(ContentSync.MissingItemsMsg.FlagAnswering | ContentSync.MissingItemsMsg.FlagOverflow, 9, ids).Encode(w);
        Assert.True(w.ToArray().Length <= ContentSync.PartBytes + 4096, "the channel's maxMessageBytes");
        var r = new NetReader(w.ToArray());
        Assert.Equal(ids, ContentSync.MissingItemsMsg.Decode(ref r).Ids);
    }

    [Fact]
    public void A_report_with_too_many_or_unsorted_or_repeated_ids_is_refused()
    {
        Assert.Throws<NetFormatException>(() =>
        {
            var r = new NetReader(new NetWriter().Byte(1).UInt32(1).VarUInt(ContentSync.MissingItemsMsg.MaxMissing + 1UL).ToArray());
            ContentSync.MissingItemsMsg.Decode(ref r);
        });
        foreach (var bad in new[] { new uint[] { 3, 2 }, [4, 4], [1, 9, 9, 10] })
            Assert.Throws<NetFormatException>(() =>
            {
                var w = new NetWriter().Byte(1).UInt32(1).VarUInt((ulong)bad.Length);
                foreach (var id in bad) w.UInt32(id);
                var r = new NetReader(w.ToArray());
                ContentSync.MissingItemsMsg.Decode(ref r);
            });
    }
}
