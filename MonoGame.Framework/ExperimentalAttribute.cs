#pragma warning disable IDE0130
namespace System.Diagnostics.CodeAnalysis;
#pragma warning restore IDE0130

#if !NET8_0_OR_GREATER

// C# compiler matches by name and constructor signature,
// so we define our internal ExperimentalAttribute for older frameworks,
// until we move away from netstandard2.1.

/// <summary>
/// This is a polyfill of the ExperimentalAttribute from .net.
/// Along with <see cref="DiagnosticId"/>, <see cref="UrlFormat"/> should be populated
/// to point at the relevant GitHub issue that documents the experimental feature.
/// </summary>
/// <param name="diagnosticId">GitHub issue ID, prefixed with "MG_EXP_"</param>
[AttributeUsage(AttributeTargets.All, Inherited = false)]
internal sealed class ExperimentalAttribute(string diagnosticId) : Attribute
{
    public string DiagnosticId { get; } = diagnosticId;
    public string UrlFormat { get; set; }
}

#endif

/// <summary>
/// Provides values to be used with <see cref="ExperimentalAttribute"/>.
/// Each feature to be guarded with <see cref="ExperimentalAttribute"/> should have their DiagnosticId and IssueUrl
/// constructed using the standard <see cref="MonoGameDiagnosticIds.DiagnosticIdPrefix"/> and <see cref="MonoGameDiagnosticIds.BaseUrl"/> values,
/// using a GitHub issue ID, so that error messages point at the relevant issue on GitHub as documentation of the feature.
/// </summary>
internal static class MonoGameDiagnosticIds
{
    private const string DiagnosticIdPrefix = "MG_EXP_";
    private const string BaseUrl = "https://github.com/MonoGame/MonoGame/issues/";

    internal static class PlatformConfiguration
    {
        private const string IssueId = "9382";
        public const string DiagnosticId = $"{DiagnosticIdPrefix}{IssueId}";
        public const string IssueUrl = $"{BaseUrl}{IssueId}";
    }
}
