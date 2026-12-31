// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using System.CommandLine;
using System.CommandLine.Help;
using System.Reflection;
using Microsoft.Xna.Framework.Content.Pipeline;
using Microsoft.Xna.Framework.Graphics;
using MonoGame.Framework.Content.Pipeline.Builder.Server;

namespace MonoGame.Framework.Content.Pipeline.Builder;

/// <summary>
/// A list of arguments used by <see cref="ContentBuilder"/>.
/// <para>Use <see cref="ContentBuilderParams.Parse"/> to acquire the arguments from the passed cli args.</para>
/// </summary>
public class ContentBuilderParams
{
    class RootOptions
    {
        private readonly Func<ParseResult, ContentBuilderParams> _contentBuilderArgsFunc;

        public RootOptions(RootCommand rootCommand)
        {
            var defaultValues = new ContentBuilderParams();

            var workingDirectoryOption = new Option<string>(name: "--workingDir")
            {
                Description = "The working directory of the content builder.",
                DefaultValueFactory = _ => defaultValues.WorkingDirectory,
                Recursive = true
            };
            rootCommand.Options.Add(workingDirectoryOption);

            var srcDirectoryOptions = new Option<string>(name: "--src")
            {
                Aliases = { "-s" },
                Description = "The source asset directory.",
                DefaultValueFactory = _ => defaultValues.SourceDirectory,
                Recursive = true
            };
            rootCommand.Options.Add(srcDirectoryOptions);

            var outputDirectoryOption = new Option<string>(name: "--output")
            {
                Aliases = { "-o" },
                Description = "The output content directory.",
                DefaultValueFactory = _ => defaultValues.OutputDirectory,
                Recursive = true
            };
            rootCommand.Options.Add(outputDirectoryOption);

            var intermediateDirectoryOption = new Option<string>(name: "--intermediate")
            {
                Aliases = { "-i" },
                Description = "The intermediate content directory.",
                DefaultValueFactory = _ => defaultValues.IntermediateDirectory,
                Recursive = true
            };
            rootCommand.Options.Add(intermediateDirectoryOption);

            var platformOption = new Option<TargetPlatform>(name: "--platform")
            {
                Aliases = { "-p" },
                Description = "The content target platform.",
                DefaultValueFactory = _ => defaultValues.Platform,
                Recursive = true
            };
            rootCommand.Options.Add(platformOption);

            var graphicsProfileOption = new Option<GraphicsProfile>(name: "--graphics-profile")
            {
                Aliases = { "-g" },
                Description = "The content graphics profile.",
                DefaultValueFactory = _ => defaultValues.GraphicsProfile,
                Recursive = true
            };
            rootCommand.Options.Add(graphicsProfileOption);

            var compressContentOption = new Option<bool>(name: "--compress")
            {
                Description = "Compress the build content files.",
                DefaultValueFactory = _ => defaultValues.CompressContent,
                Recursive = true
            };
            rootCommand.Options.Add(compressContentOption);

            var logLevelOption = new Option<LogLevel>(name: "--loglevel")
            {
                Aliases = { "-l" },
                Description = "The log level of messages that get outputed to the console.",
                DefaultValueFactory = _ => defaultValues.LogLevel,
                Recursive = true
            };
            rootCommand.Options.Add(logLevelOption);

            var maxDegreeOfParallelismOption = new Option<int>(name: "--max-degree-of-parallelism")
            {
                Aliases = { "-m" },
                Description = "The maximum number of concurrent content build tasks. If left out or set at a value less than 1, defaults to the CPU core count.",
                DefaultValueFactory = _ => defaultValues.MaxDegreeOfParallelism,
                Recursive = true
            };
            rootCommand.Options.Add(maxDegreeOfParallelismOption);

            _contentBuilderArgsFunc = (parseResult) =>
            {
                var workingDir = parseResult.GetValue(workingDirectoryOption) ?? defaultValues.WorkingDirectory;
                return new ContentBuilderParams
                {
                    WorkingDirectory = workingDir,
                    SourceDirectory = MakeRelative(workingDir, parseResult.GetValue(srcDirectoryOptions) ?? defaultValues.SourceDirectory),
                    OutputDirectory = MakeRelative(workingDir, parseResult.GetValue(outputDirectoryOption) ?? defaultValues.OutputDirectory),
                    IntermediateDirectory = MakeRelative(workingDir, parseResult.GetValue(intermediateDirectoryOption) ?? defaultValues.IntermediateDirectory),
                    Platform = parseResult.GetValue(platformOption),
                    GraphicsProfile = parseResult.GetValue(graphicsProfileOption),
                    CompressContent = parseResult.GetValue(compressContentOption),
                    LogLevel = parseResult.GetValue(logLevelOption),
                    MaxDegreeOfParallelism = parseResult.GetValue(maxDegreeOfParallelismOption)
                };
            };
        }

        public ContentBuilderParams GetBoundValue(ParseResult parseResult) => _contentBuilderArgsFunc(parseResult);
    }

    class ServerOptions
    {
        private static readonly MethodInfo _createOptionMethod =
            typeof(ServerOptions).GetMethod(nameof(CreateOption), BindingFlags.NonPublic | BindingFlags.Static)!;

        private readonly Func<ParseResult, List<ContentServer>> _contentBuilderArgsFunc;

        public ServerOptions(Command rootCommand)
        {
            var contentServers = new List<ContentServer>();
            var options = new List<(Type, PropertyInfo, Option)>();

            foreach (var serverType in ContentBuilderHelper.GetServerTypes())
            {
                var contentServer = (ContentServer)Activator.CreateInstance(serverType)!;
                foreach (var (attribute, propertyInfo) in ContentBuilderHelper.GetServerProperties(serverType))
                {
                    var option = (Option)_createOptionMethod
                        .MakeGenericMethod(propertyInfo.PropertyType)
                        .Invoke(null, [
                            "--" + attribute.Name,
                            attribute.Description,
                            (Func<object?>)(() => propertyInfo.GetValue(contentServer))
                        ])!;
                    rootCommand.Options.Add(option);

                    options.Add((serverType, propertyInfo, option));
                }
                contentServers.Add(contentServer);
            }

            _contentBuilderArgsFunc = (parseResult) =>
            {
                foreach (var (type, propInfo, option) in options)
                {
                    var value = parseResult.GetResult(option)?.GetValueOrDefault<object>();
                    if (value != null)
                    {
                        var server = contentServers.Find(s => s.GetType() == type);
                        propInfo.SetValue(server, value);
                    }
                }

                return contentServers;
            };
        }

        // The option type is only known at runtime, so this gets invoked through reflection.
        private static Option CreateOption<T>(string name, string description, Func<object?> getDefaultValue) =>
            new Option<T>(name: name)
            {
                Description = description,
                DefaultValueFactory = _ => (T)getDefaultValue()!,
                Recursive = true
            };

        public List<ContentServer> GetBoundValue(ParseResult parseResult) => _contentBuilderArgsFunc(parseResult);
    }

    /// <summary>
    /// Set the mode in which the content builder is run in. See <see cref="ContentBuilderMode"/> for available modes.
    /// </summary>
    /// <value><see cref="ContentBuilderMode.None"/> by default.</value>
    public ContentBuilderMode Mode { get; set; } = ContentBuilderMode.None;

    /// <summary>
    /// Gets or sets the working directory of the <see cref="ContentBuilder"/>.
    /// </summary>
    /// <value><see cref="Directory.GetCurrentDirectory"/> by default.</value>
    public string WorkingDirectory { get; set; } = Directory.GetCurrentDirectory();

    /// <summary>
    /// Gets or sets the location of the content relative to the <see cref="WorkingDirectory"/>.
    /// </summary>
    /// <value><c>Content</c> by default.</value>
    public string SourceDirectory { get; set; } = "Content";

    /// <summary>
    /// Gets the rooted location of <see cref="SourceDirectory"/>.
    /// </summary>
    public string RootedSourceDirectory => MakeRooted(SourceDirectory);

    /// <summary>
    /// Gets or sets the location for the content output relative to the <see cref="WorkingDirectory"/>.
    /// </summary>
    /// <value><c>bin/Content</c> by default.</value>
    public string OutputDirectory { get; set; } = "bin/Content";

    /// <summary>
    /// Gets the rooted location of <see cref="OutputDirectory"/>.
    /// </summary>
    public string RootedOutputDirectory => MakeRooted(OutputDirectory);

    /// <summary>
    /// Gets or sets the location for the intermediate files for content build relative to the <see cref="WorkingDirectory"/>.
    /// </summary>
    /// <value><c>obj/Content</c> by default.</value>
    public string IntermediateDirectory { get; set; } = "obj/Content";

    /// <summary>
    /// Gets the rooted location of <see cref="IntermediateDirectory"/>.
    /// </summary>
    public string RootedIntermediateDirectory => MakeRooted(IntermediateDirectory);

    /// <summary>
    /// Gets or sets the desired platform for <see cref="ContentBuilder"/> to build the content for.
    /// </summary>
    /// <value><see cref="TargetPlatform.DesktopGL"/> by default.</value>
    public TargetPlatform Platform { get; set; } = TargetPlatform.DesktopGL;

    /// <summary>
    /// Gets or sets the desired graphics profile for <see cref="ContentBuilder"/> to build the content for.
    /// </summary>
    /// <value><see cref="GraphicsProfile.HiDef"/> by default.</value>
    public GraphicsProfile GraphicsProfile { get; set; } = GraphicsProfile.HiDef;

    /// <summary>
    /// Gets or sets if <see cref="ContentBuilder"/> should compress each built content file.
    /// </summary>
    /// <value><c>false</c> by default.</value>
    public bool CompressContent { get; set; } = false;

    /// <summary>
    /// Gets or sets the logging level of information that <see cref="ContentBuilder"/> will display to console.
    /// </summary>
    /// <value><see cref="LogLevel.Info"/> by default.</value>
    public LogLevel LogLevel { get; set; } = LogLevel.Info;

    private int _maxDegreeOfParallelism = Environment.ProcessorCount;

    /// <summary>
    /// Gets or sets the maximum number of concurrent content build tasks.
    /// Values less than or equal to 0 are normalized to <see cref="Environment.ProcessorCount"/>.
    /// </summary>
    /// <value><see cref="Environment.ProcessorCount"/> by default.</value>
    public int MaxDegreeOfParallelism
    {
        get => _maxDegreeOfParallelism;
        set => _maxDegreeOfParallelism = value > 0
            ? value
            : Environment.ProcessorCount;
    }

    /// <summary>
    /// Should the <see cref="ContentBuilder"/> rebuild all the assets and ignore the content cache.
    /// </summary>
    /// <value><c>false</c> by default.</value>
    public bool Rebuild { get; set; } = false;

    /// <summary>
    /// Should the <see cref="ContentBuilder"/> skip cleaning up old content cache data after the build is finished in <see cref="ContentBuilderMode.Builder"/> mode.
    /// </summary>
    /// <value><c>false</c> by default.</value>
    public bool SkipClean { get; set; } = false;

    /// <summary>
    /// A list of servers to start up when the <see cref="Mode"/> is set to <see cref="ContentBuilderMode.Server"/>.
    /// </summary>
    /// <value>A collection of <see cref="ContentServer"/> classes found by scaning all referenced assemblies.</value>
    public List<ContentServer> Servers { get; set; } = []; // TODO: Fix command line display

    /// <summary>
    /// Parses out the main entry point args into a <see cref="ContentBuilderParams"/> to be used by <see cref="ContentBuilder"/>.
    /// </summary>
    /// <param name="args">Arguments passed to the main entry point of the app.</param>
    /// <returns>
    /// <see cref="ContentBuilderParams"/> containing the parsed arguments, or an empty <see cref="ContentBuilderParams"/> if no arguments were passed.
    /// </returns>
    public static ContentBuilderParams Parse(params string[] args)
    {
        var ret = new ContentBuilderParams();
        var defaultValues = new ContentBuilderParams();
        var rootCommand = new RootCommand("Content builder and conntent server for MonoGame.");
        var rootOptions = new RootOptions(rootCommand);

        var buildCommand = new Command("build", "Build all the content.");
        var rebuildOption = new Option<bool>(name: "--rebuild")
        {
            Description = "Should the builder rebuild all the assets and ignore the content cache.",
            DefaultValueFactory = _ => defaultValues.Rebuild
        };
        buildCommand.Options.Add(rebuildOption);
        var skipCleanOption = new Option<bool>(name: "--skip-clean")
        {
            Description = "Should the builder skip cleaning up old content cache data after the build is finished.",
            DefaultValueFactory = _ => defaultValues.SkipClean
        };
        buildCommand.Options.Add(skipCleanOption);
        buildCommand.SetAction(parseResult =>
        {
            ret = rootOptions.GetBoundValue(parseResult);
            ret.Mode = ContentBuilderMode.Builder;
            ret.Rebuild = parseResult.GetValue(rebuildOption);
            ret.SkipClean = parseResult.GetValue(skipCleanOption);
        });
        rootCommand.Subcommands.Add(buildCommand);

        var serverCommand = new Command("server", "Start a content server.");
        var serverOptions = new ServerOptions(serverCommand);
        serverCommand.SetAction(parseResult =>
        {
            ret = rootOptions.GetBoundValue(parseResult);
            ret.Mode = ContentBuilderMode.Server;
            ret.Servers = serverOptions.GetBoundValue(parseResult);
        });
        rootCommand.Subcommands.Add(serverCommand);

        var parseResult = rootCommand.Parse(args ?? []);
        parseResult.Invoke();

        bool helpShown = parseResult.Action is HelpAction;
        if (helpShown)
        {
            ret.Mode = ContentBuilderMode.None;
        }

        return ret;
    }

    private string MakeRooted(string path)
    {
        if (!Path.IsPathRooted(path))
            path = Path.Combine(WorkingDirectory, path);

        return Path.GetFullPath(path);
    }

    private static string MakeRelative(string workingDir, string path)
    {
        if (!Path.IsPathRooted(path))
            return FileHelper.NormalizeDirectorySeparators(path);

        // Note this may still return an absolute path in the case
        // that these directories are on different drives.
        return Path.GetRelativePath(workingDir, path);
    }
}
