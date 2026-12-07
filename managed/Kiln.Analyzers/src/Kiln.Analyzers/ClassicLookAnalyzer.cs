// SPDX-License-Identifier: MIT
using System;
using System.Collections.Immutable;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Diagnostics;
using Microsoft.CodeAnalysis.Operations;

namespace Kiln.Analyzers;

/// <summary>
/// KILN150 (Kiln.Ui, docs/kiln/modding/analyzers.md): a <c>Ui.Window</c> or <c>Ui.Screen</c> of a mod built for mod API 0.2.35 or later
/// that says nothing about <c>ClassicLook</c>. From 0.2.35 (0.2.0-dev.32.2) Kiln draws the windows of a mod built for it in the game's look
/// (the game's UI scale, 21-unit text); a mod made for an older API keeps the classic look (UiBackdrop.Since, UiWindowChrome.NewLookFor).
/// Rebuilding a mod on a newer SDK crosses that line without a change in its code, and a window sized from the font size came out about twice
/// as large (Auto Loot 0.2.31, More Flame Altars 0.5.8). A warning, never an error: the game look may be what the mod wants.
/// What it reads: the options written in the call (omitted, <c>null</c>, or a <c>new UiWindowOptions { ... }</c> / <c>new UiScreenOptions { ... }</c>);
/// options that come from a variable or a call are not looked into. A <c>ClassicLook</c> (either value), a <c>Theme</c> or
/// <c>Style = UiStyle.Kiln</c> (which ignore ClassicLook) says the look was chosen.
/// </summary>
[DiagnosticAnalyzer(LanguageNames.CSharp)]
public sealed class ClassicLookAnalyzer : DiagnosticAnalyzer
{
    /// <summary>The mod API that brings the game look to a mod's windows: Kiln.Ui's UiBackdrop.Since (change this with it).</summary>
    internal static readonly Version Since = new(0, 2, 35);

    private readonly Func<Compilation, string?> _stamped;

    public ClassicLookAnalyzer() => _stamped = StampedApi;

    /// <summary>Tests: the stamped Kiln.Api's mod API (null: a Kiln.Api built without git) in place of the one the compilation has.</summary>
    internal ClassicLookAnalyzer(string? stampedApi) => _stamped = _ => stampedApi;

    public override ImmutableArray<DiagnosticDescriptor> SupportedDiagnostics => ImmutableArray.Create(Descriptors.ClassicLookNotSaid);

    public override void Initialize(AnalysisContext context)
    {
        context.ConfigureGeneratedCodeAnalysis(GeneratedCodeAnalysisFlags.None);
        context.EnableConcurrentExecution();
        context.RegisterCompilationStartAction(start =>
        {
            var ui = start.Compilation.GetTypeByMetadataName("Kiln.Ui");
            if (ui is null) return;
            if (BuiltFor(_stamped(start.Compilation), Declared(start.Options)) is not { } built || built < Since) return;
            var api = built.ToString();
            start.RegisterOperationAction(ctx => Call(ctx, ui, api), OperationKind.Invocation);
        });
    }

    private static void Call(OperationAnalysisContext ctx, INamedTypeSymbol ui, string api)
    {
        var call = (IInvocationOperation)ctx.Operation;
        var m = call.TargetMethod;
        if (m.Name is not ("Window" or "Screen") || !SymbolEqualityComparer.Default.Equals(m.ContainingType, ui)) return;
        var arg = call.Arguments.FirstOrDefault(a => a.Parameter?.Name == "options");
        var value = arg?.Value;
        while (value is IConversionOperation conversion) value = conversion.Operand;
        var said = value switch
        {
            null => false,                                                      // the parameter's default
            _ when arg!.ArgumentKind == ArgumentKind.DefaultValue => false,
            { ConstantValue: { HasValue: true, Value: null } } => false,        // null
            IObjectCreationOperation create => ChoseItsLook(create),
            _ => true,                                                          // a variable or a call: not looked into
        };
        if (said) return;
        var at = call.Syntax is InvocationExpressionSyntax inv ? inv.Expression.GetLocation() : call.Syntax.GetLocation();
        ctx.ReportDiagnostic(Diagnostic.Create(Descriptors.ClassicLookNotSaid, at, "Ui." + m.Name, api));
    }

    // new UiWindowOptions { ... }: ClassicLook (true or false), a Theme, or Style = UiStyle.Kiln, which draws as it always did; a Style
    // that is no constant (a variable or a call) is not looked into, as options from a variable are not
    private static bool ChoseItsLook(IObjectCreationOperation create)
    {
        foreach (var init in create.Initializer?.Initializers ?? ImmutableArray<IOperation>.Empty)
        {
            if (init is not ISimpleAssignmentOperation { Target: IPropertyReferenceOperation target } assign) continue;
            if (target.Property.Name is "ClassicLook" or "Theme") return true;
            if (target.Property.Name != "Style") continue;
            if (assign.Value.ConstantValue is not { HasValue: true } style) return true;
            if (target.Property.Type.GetMembers("Kiln").OfType<IFieldSymbol>().FirstOrDefault() is { HasConstantValue: true } kiln &&
                Equals(style.Value, kiln.ConstantValue)) return true;
        }
        return false;
    }

    // What Kiln.Host reads as the mod API a mod was made for (ModApiBuiltFor): the Kiln.Api the mod compiles against when that build is
    // stamped (its Kiln.Mods.ApiVersion: the SDK writes it as kilnBuild.api), else the lowest version the mod's apiVersion admits.
    private static string? StampedApi(Compilation c) =>
        c.GetTypeByMetadataName("Kiln.Mods") is { } mods && IsStamped(mods.ContainingAssembly) &&
        mods.GetMembers("ApiVersion").OfType<IFieldSymbol>().FirstOrDefault() is { IsConst: true, ConstantValue: string api } ? api : null;

    // the project's own kiln.mod.json "apiVersion" (it wins, as in the SDK's manifest task), else KilnApiVersion
    private static string? Declared(AnalyzerOptions options)
    {
        foreach (var file in options.AdditionalFiles)
        {
            if (!string.Equals(Path.GetFileName(file.Path), "kiln.mod.json", StringComparison.OrdinalIgnoreCase)) continue;
            if (file.GetText()?.ToString() is { } text && JsonSpans.Parse(text)?.Find("apiVersion")?.Value is { Type: JsonSpans.Kind.String } v) return v.Text;
            break;
        }
        return options.AnalyzerConfigOptionsProvider.GlobalOptions.TryGetValue("build_property.KilnApiVersion", out var property) ? property : null;
    }

    // Kiln.Api built from git carries [assembly: AssemblyMetadata("Kiln.Build", ...)] (managed/Directory.Build.targets): the stamp the SDK
    // turns into kilnBuild. A build without it has no kilnBuild.api, and the host falls back to the apiVersion.
    private static bool IsStamped(IAssemblySymbol asm) =>
        asm.GetAttributes().Any(a => a.AttributeClass?.Name == "AssemblyMetadataAttribute" && a.ConstructorArguments.Length == 2 &&
                                     a.ConstructorArguments[0].Value as string == "Kiln.Build");

    /// <summary>The stamped Kiln.Api's mod API when there is one, else the floor of <paramref name="declared"/>; a pre-release counts as its
    /// release (major.minor.patch only, as in Kiln.Host's ModApiBuiltFor).</summary>
    internal static Version? BuiltFor(string? stampedApi, string? declared) =>
        stampedApi is not null && Parse(stampedApi) is { } built ? built : declared is null ? null : Floor(declared);

    private static readonly Regex AfterOperator = new(@"(>=|<=|>|<|=|\^|~)\s+", RegexOptions.CultureInvariant);

    // the lowest version a range admits: bare versions, comparators, ^ ~ =, hyphen ranges, wildcards and "||" alternatives (the smallest
    // alternative); null for what it cannot read (a Maven interval, words)
    private static Version? Floor(string text)
    {
        Version? floor = null;
        foreach (var alternative in text.Split(new[] { "||" }, StringSplitOptions.None))
        {
            if (alternative.Trim().Length == 0) return null;
            var lo = new Version(0, 0, 0);
            var skip = false;
            foreach (var token in AfterOperator.Replace(alternative.Trim(), "$1").Split(new[] { ' ', ',', '\t' }, StringSplitOptions.RemoveEmptyEntries))
            {
                if (skip) { skip = false; continue; }            // the top of a hyphen range
                if (token == "-") { skip = true; continue; }
                if (token == "*" || token.StartsWith("<", StringComparison.Ordinal)) continue;
                if (Parse(token.TrimStart('>', '=', '^', '~')) is not { } v) return null;
                if (v > lo) lo = v;
            }
            if (floor is null || lo < floor) floor = lo;
        }
        return floor;
    }

    // 1, 1.2, 1.2.3, wildcard parts (x, X, *: the rest is 0), -pre and +build ignored; null when it is no version
    private static Version? Parse(string text)
    {
        var s = text.Trim();
        var cut = s.IndexOfAny(new[] { '+', '-' });
        if (cut == 0) return null;
        if (cut > 0) s = s.Substring(0, cut);
        var parts = new int[3];
        var given = s.Split('.');
        if (given.Length > 3) return null;
        for (var i = 0; i < given.Length; i++)
        {
            if (given[i] is "x" or "X" or "*") break;
            if (given[i].Length is 0 or > 9 || !given[i].All(ch => ch is >= '0' and <= '9')) return null;
            parts[i] = int.Parse(given[i], System.Globalization.CultureInfo.InvariantCulture);
        }
        return new Version(parts[0], parts[1], parts[2]);
    }
}
