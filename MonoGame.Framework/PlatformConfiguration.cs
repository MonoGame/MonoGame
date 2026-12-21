// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using System.Diagnostics.CodeAnalysis;

namespace MonoGame.Framework;

/// <summary>
/// Allows configuring platform-specific framework parameters.
/// </summary>
/// <remarks>
/// <para>
/// Settings should be applied in <c>Program.Main()</c> before creating the <see cref="Microsoft.Xna.Framework.Game"/> instance.
/// Platform backends read these values before or during device initialization.
/// </para>
/// </remarks>
[Experimental(MonoGameDiagnosticIds.PlatformConfiguration.DiagnosticId, UrlFormat = MonoGameDiagnosticIds.PlatformConfiguration.IssueUrl)]
public static partial class PlatformConfiguration
{
}
