// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using System;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

// Allow ModuleInitializer
#pragma warning disable CA2255

internal static class PipelineResolver
{
    private static IntPtr _handle;

    [ModuleInitializer]
    internal static void Register()
    {
        NativeLibrary.SetDllImportResolver(typeof(PipelineResolver).Assembly, Resolve);
    }

    static IntPtr Resolve(string libraryName, Assembly assembly, DllImportSearchPath? searchPath)
    {
        // Only try to resolve the pipeline dll!
        if (!libraryName.Equals("mgpipeline", StringComparison.OrdinalIgnoreCase))
            return IntPtr.Zero;

        // Have we already resolved it before?
        if (_handle != IntPtr.Zero)
            return _handle;

        string file, rid;
        if (OperatingSystem.IsWindows())
        {
            file = "mgpipeline.dll";
            rid = RuntimeInformation.ProcessArchitecture == Architecture.Arm64 ? "win-arm64" : "win-x64";
        }
        else if (OperatingSystem.IsMacOS())
        {
            file = "libmgpipeline.dylib";
            rid = "osx";
        }
        else
        {
            file = "libmgpipeline.so";
            rid = RuntimeInformation.ProcessArchitecture == Architecture.Arm64 ? "linux-arm64" : "linux-x64";
        }

        // Check the location of our current assembly as well
        // as the stock assembly resolver search directory.
        var searchPaths = new[] { Path.GetDirectoryName(assembly.Location), AppContext.BaseDirectory };

        foreach (var dir in searchPaths)
        {
            if (string.IsNullOrEmpty(dir))
                continue;

            var path = Path.Combine(dir, "runtimes", rid, "native", file);
            if (NativeLibrary.TryLoad(path, out var handle))
            {
                _handle = handle;
                return _handle;
            }
        }

        // If we got here we failed to find it.  We fallback
        // to the normal .NET assembly search to handle things.
        return IntPtr.Zero;
    }
}
