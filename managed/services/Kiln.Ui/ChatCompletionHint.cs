// SPDX-License-Identifier: MIT
// GitHub #44 leftovers (0.2.0-dev.32.24): the Tab completion list's usage hint. Under the matches, the command of the match
// that is chosen (or pointed at, else the first) shows its usage line and description: the same words the Kiln menu's
// Commands browser shows, from the same list (CommandBrowser.Model.Reply, asked once per server since 32.24). Client only;
// nothing new crosses kiln:chat (v1, frozen). A server that does not share its list (vanilla, older Kiln): no hint, the list
// as before. Pure (Kiln.Ui.Tests); ChatCompletionPanel draws it.
namespace Kiln;

internal static class ChatCompletionHint
{
    /// <summary>The usage line (with the server's prefix) and the description of the command <paramref name="line"/> (a
    /// completion match as it would stand in the chat field) belongs to; null when the list has no such command. With several
    /// usage lines, the one whose words fit the words of <paramref name="line"/> best (a placeholder fits any word).</summary>
    internal static (string Usage, string Description)? For(CommandIndexReply? index, string line)
    {
        if (index is not { Prefix.Length: > 0 } || !line.StartsWith(index.Prefix, StringComparison.Ordinal)) return null;
        var words = line[index.Prefix.Length..].Split(' ', StringSplitOptions.RemoveEmptyEntries);
        if (words.Length == 0) return null;
        var entry = index.Commands.FirstOrDefault(c => Same(c.Name, words[0])) ??
                    index.Commands.FirstOrDefault(c => c.Aliases.Any(a => Same(a, words[0])));
        if (entry is null) return null;
        string? best = null;
        var bestScore = -1;
        foreach (var usage in entry.Usage)
        {
            var score = Fit(usage.Split(' ', StringSplitOptions.RemoveEmptyEntries), words);
            if (score > bestScore) (best, bestScore) = (usage, score);
        }
        return (index.Prefix + (best ?? entry.Usage.FirstOrDefault() ?? entry.Name), entry.Description);
    }

    // How many of the typed words after the command a usage line's words take (-1: a literal word differs); the last typed
    // word may be the start of a literal (it is being completed).
    private static int Fit(string[] usage, string[] typed)
    {
        var score = 0;
        for (var i = 1; i < typed.Length && i < usage.Length; i++)
        {
            var u = usage[i];
            if (u.StartsWith('<') || u.StartsWith('[')) continue;
            if (Same(u, typed[i]) || (i == typed.Length - 1 && u.StartsWith(typed[i], StringComparison.OrdinalIgnoreCase))) score++;
            else return -1;
        }
        return score;
    }

    private static bool Same(string a, string b) => string.Equals(a, b, StringComparison.OrdinalIgnoreCase);
}
