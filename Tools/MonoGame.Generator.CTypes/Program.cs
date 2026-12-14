// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using MonoGame.Generator.CTypes;
using System;
using System.IO;
using System.Reflection;

void GenerateCTypeBindings(string repoDirectory, string outputDirectory, string assemblyPath, string namespacePrefix)
{
    var monogamePlatformDir = Path.GetFullPath(Path.Combine(repoDirectory, outputDirectory));
    var monogameFrameworkPath = Path.GetFullPath(Path.Combine(repoDirectory, assemblyPath));

    AppDomain.CurrentDomain.AssemblyResolve += (sender, args) =>
    {
        var folder = Path.GetDirectoryName(monogameFrameworkPath);
        var name = new AssemblyName(args.Name).Name + ".dll";
        var candidate = Path.Combine(folder, name);
        if (File.Exists(candidate))
            return Assembly.LoadFrom(candidate);
        return null;
    };

    var assembly = Assembly.LoadFile(monogameFrameworkPath);
    var enumWritter = new EnumWritter();
    var structWritter = new StructWritter(enumWritter);

    if (!Directory.Exists(monogamePlatformDir))
        Directory.CreateDirectory(monogamePlatformDir);

    try
    {
        foreach (var type in assembly.GetTypes())
        {
            // Look for our interop types.
            if (!type.FullName!.StartsWith(namespacePrefix))
                continue;

            // All our interop pinvokes are static classes.
            if (!type.IsClass || !type.IsAbstract || !type.IsSealed)
                continue;
          
            var writter = new PinvokeWritter(type, structWritter, enumWritter);
            foreach (var method in type.GetMethods(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static))
                writter.Append(method);

            writter.Flush(monogamePlatformDir);
        }
    }
    catch (ReflectionTypeLoadException ex)
    {
        Console.WriteLine($"ReflectionTypeLoadException: {ex.Message}");
        foreach (var loaderEx in ex.LoaderExceptions)
            Console.WriteLine(loaderEx?.ToString());
        throw;
    }

    enumWritter.Flush(monogamePlatformDir);
    structWritter.Flush(monogamePlatformDir);

    Console.WriteLine($"Generated `{Path.GetFileName(monogameFrameworkPath)}` CTypes!");
}

// We use the artifact directory to get to the repo root.
var repoDirectory = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "../../../../../");

if (args.Length < 3)
{
    Console.WriteLine($"MonoGame.Generator.CTypes");
    Console.WriteLine($"\tMonoGame.Generator.CTypes.EXE <output dir> <assembly path> <namespace prefix>");
    Console.WriteLine();
    Console.WriteLine($"Invalid command line!");
    return 1;
}

try
{
    GenerateCTypeBindings(repoDirectory, args[0], args[1], args[2]);
}
catch (Exception ex)
{
    Console.WriteLine($"MonoGame.Generator.CTypes failed!");
    Console.WriteLine(ex.Message);
    Console.WriteLine(ex.StackTrace);
    return 1;
}

return 0;
