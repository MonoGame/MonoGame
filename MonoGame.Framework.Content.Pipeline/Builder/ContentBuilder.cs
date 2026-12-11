// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using System.Collections;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using Microsoft.Xna.Framework.Content.Pipeline;
using Microsoft.Xna.Framework.Content.Pipeline.Serialization.Compiler;
using MonoGame.Framework.Content.Pipeline.Builder.Logger;
using MonoGame.Framework.Content.Pipeline.Builder.Server;

namespace MonoGame.Framework.Content.Pipeline.Builder;

/// <summary>
/// This class is the entry point for the content builder system.
/// </summary>
public abstract class ContentBuilder
{
    private class ContentRequest
    {
        public required string InputPath { get; init; }

        public required ContentInfo ContentInfo { get; init; }

        public required ContentServer Server { get; set; }

        public required ContentRequestedArgs Args { get; set; }
    }

    private class SkipLogException() : Exception;

    /// <summary>
    /// Flushes the content cache when the build is cut short by CTRL+C, CTRL+Break, terminal shutdown
    /// or any kin d of termination request, so that the content that was processed so far isn't rebuilt next time.
    /// Hard kills can't be intercepted.
    /// </summary>
    private sealed class InterruptCacheFlush : IDisposable
    {
        private static readonly PosixSignal[] Signals =
            [
                PosixSignal.SIGINT,
                PosixSignal.SIGQUIT,
                PosixSignal.SIGHUP,
                PosixSignal.SIGTERM,
            ];

        private readonly List<PosixSignalRegistration> _registrations = [];

        public InterruptCacheFlush(ContentBuilder builder)
        {
            foreach (var signal in Signals)
            {
                try
                {
                    _registrations.Add(PosixSignalRegistration.Create(signal, _ => builder.FlushCacheOnInterrupt()));
                }
                catch (PlatformNotSupportedException)
                {
                    Debug.WriteLine($"{signal} signal doesn't exist on this platform.");
                }
                catch (IOException ex)
                {
                    Trace.TraceWarning($"Encountered error while attempting to register signal handler: {ex}");
                }
            }
        }

        public void Dispose()
        {
            foreach (var registration in _registrations)
            {
                registration.Dispose();
            }
        }
    }

    internal static readonly StringComparer PathComparer =
        OperatingSystem.IsWindows() || OperatingSystem.IsMacOS()
            ? StringComparer.OrdinalIgnoreCase
            : StringComparer.Ordinal;

    private readonly Queue<ContentRequest> _contentRequestQueue = [];
    private readonly object _contentRequestLock = new();
    private readonly Dictionary<string, List<ContentInfo>> _content = [];

    /// <summary>
    /// Destination to source mapping.
    /// </summary>
    private readonly Dictionary<string, string> _outputContent = new(PathComparer);

    internal ContentBuildCoordinator Coordinator { get; } = new(PathComparer);

    private readonly Lazy<ContentCompiler> _compiler = new(static () => new ContentCompiler());

    private uint _failedToBuild;
    private uint _succeededToBuild;

    /// <summary>
    /// Parameters to be used by the <see cref="ContentBuilder"/> or any of its subsystems.
    ///
    /// Can be passed from CLI args, see <see cref="Run(string[])"/>.
    /// </summary>
    public ContentBuilderParams Parameters { get; set; } = new ContentBuilderParams();

    /// <summary>
    /// Gets or sets the logger to be used by the <see cref="ContentBuilder"/>.
    /// </summary>
    /// <value><see cref="ContentBuildLogger"/> by default.</value>
    public ContentBuildLogger Logger { get; set; } = new ContentBuilderLogger();

    /// <summary>
    /// Gets or sets the content cahcing system to be used by the <see cref="ContentBuilder"/>.
    /// </summary>
    public virtual IContentCache ContentCache { get; init; } = new ContentCache();

    /// <summary>
    /// Called to build system to gather information about how to handle the content. It gets called only once during initialization.
    /// </summary>
    /// <returns>An <see cref="IContentCollection"/> that contains information about the content handling.</returns>
    public abstract IContentCollection GetContentCollection();

    /// <summary>
    /// Returns the number of content items that failed to build.
    /// </summary>
    public uint FailedToBuild
    {
        get => Volatile.Read(ref _failedToBuild);
        private set => Interlocked.Exchange(ref _failedToBuild, value);
    }

    /// <summary>
    /// Returns the number of content items that built successfully.
    /// </summary>
    public uint SucceededToBuild
    {
        get => Volatile.Read(ref _succeededToBuild);
        private set => Interlocked.Exchange(ref _succeededToBuild, value);
    }

    /// <summary>
    /// Initiates a build of the specified asset and then writes down the result to disk..
    /// </summary>
    /// <param name="relativeSrcPath">A relative path to the source asset.</param>
    /// <param name="contentInfo">The desired <see cref="ContentInfo"/> to be used for the content building.</param>
    /// <param name="relativeDstPath">Optional name of the final compiled content.</param>
    /// <param name="parentContext">Set when building content dependencies by the ContentProcessorContext.</param>
    /// <returns>The complete name of the final compiled content including the content root.</returns>
    public string? BuildAndWriteContent(string relativeSrcPath, ContentInfo contentInfo, string? relativeDstPath = null, ContentProcessorContext? parentContext = null)
    {
        // If we get a absolute path to a source asset try
        // to make it relative as ProcessContent expects that.
        if (Path.IsPathRooted(relativeSrcPath))
        {
            if (parentContext != null)
            {
                var assetRoot = PathHelper.NormalizeDirectory(parentContext.ProjectDirectory);
                relativeSrcPath = PathHelper.GetRelativePath(assetRoot, relativeSrcPath);
            }
        }

        Logger.PushFile(Path.Combine(Parameters.RootedSourceDirectory, relativeSrcPath));
        try
        {
            ProcessContent(relativeSrcPath, contentInfo, true, ref relativeDstPath, parentContext);
            Interlocked.Increment(ref _succeededToBuild);

            return relativeDstPath;
        }
        catch (Exception ex)
        {
            Interlocked.Increment(ref _failedToBuild);
            if (ex is not SkipLogException)
            {
                Logger.Log(LogLevel.Error, $"Content failed to build: {ex}");
            }

            return parentContext != null ? throw new SkipLogException() : null;
        }
        finally
        {
            Logger.PopFile();
        }
    }

    /// <summary>
    /// Initiates a build of the specified asset and then loads the result into memory.
    /// </summary>
    /// <param name="relativeSrcPath">A relative path to the source asset.</param>
    /// <param name="contentInfo">The desired <see cref="ContentInfo"/> to be used for the content building.</param>
    /// <param name="relativeDstPath">The desired relative output path.</param>
    /// <param name="parentContext">Only set when the method is being called by the ContentProcessorContext to build one of its children.</param>
    /// <returns>The built object that the <see cref="IContentProcessor.Process(object, ContentProcessorContext)"/> returned.</returns>
    public object? BuildAndLoadContent(string relativeSrcPath, ContentInfo contentInfo, string? relativeDstPath = null, ContentProcessorContext? parentContext = null)
    {
        if (Path.IsPathRooted(relativeSrcPath))
        {
            if (parentContext != null)
            {
                var assetRoot = PathHelper.NormalizeDirectory(parentContext.ProjectDirectory);
                relativeSrcPath = PathHelper.GetRelativePath(assetRoot, relativeSrcPath);
            }
        }

        Logger.PushFile(Path.Combine(Parameters.RootedSourceDirectory, relativeSrcPath));
        try
        {
            var content = ProcessContent(relativeSrcPath, contentInfo, false, ref relativeDstPath, parentContext);
            Interlocked.Increment(ref _succeededToBuild);

            return content;
        }
        catch (Exception ex)
        {
            Interlocked.Increment(ref _failedToBuild);
            if (ex is not SkipLogException)
            {
                Logger.Log(LogLevel.Error, $"Content failed to build: {ex}");
            }
            if (parentContext != null)
            {
                throw new SkipLogException();
            }
        }
        finally
        {
            Logger.PopFile();
        }

        return null;
    }

    private object? ProcessContent(string relativeSrcPath,
        ContentInfo contentInfo,
        bool writeToDisk,
        ref string? relativeDstPath,
        ContentProcessorContext? parentContext)
    {
        if (string.IsNullOrEmpty(relativeDstPath))
        {
            relativeDstPath = relativeSrcPath.GetDestinationPath(contentInfo.ShouldBuild, contentInfo.GetOutputPath);
        }
        else if (contentInfo.ShouldBuild && !relativeDstPath.EndsWith(".xnb", StringComparison.OrdinalIgnoreCase))
        {
            relativeDstPath += ".xnb";
        }

        if (contentInfo.ShouldBuild) // ensure importer and processor are set
        {
            if (!ContentBuilderHelper.GetImporter(relativeSrcPath, contentInfo.Importer, out IContentImporter importer))
            {
                Logger.Log(LogLevel.Warning, "Importer: Not found");
                return null;
            }
            if (!ContentBuilderHelper.GetProcessor(importer, contentInfo.Processor, out IContentProcessor processor))
            {
                Logger.Log(LogLevel.Warning, "Processor: Not found");
                return null;
            }
            if (contentInfo.Importer != importer || contentInfo.Processor != processor)
            {
                contentInfo = new ContentInfo(contentInfo.ContentRoot, contentInfo.ShouldBuild, importer, processor, contentInfo.GetOutputPath);
            }
        }

        var relativeDestPath = Path.Combine(contentInfo.ContentRoot, relativeDstPath).Sanitize();
        var buildHash = contentInfo.ShouldBuild
            ? contentInfo.MakeBuildHash()
            : 0;

        // Dependency content that is imported/processed gets a
        // hash code appended to the file name to avoid conflicts.
        if (parentContext != null && contentInfo.ShouldBuild)
        {
            relativeDestPath = $"{relativeDestPath[..^4]}.{buildHash:x}.xnb";
        }

        // Return the caller the final completed content path.
        relativeDstPath = relativeDestPath;

        if (!writeToDisk)
        {
            return Coordinator.RunInMemoryBuild(
                relativeDestPath,
                $"{relativeSrcPath}#{buildHash:x}",
                () => ExecuteBuild(relativeSrcPath, contentInfo, writeToDisk: false, relativeDestPath, parentContext, out _));
        }

        Coordinator.RunSingleFlight(
            relativeSrcPath,
            relativeDestPath,
            buildHash,
            () =>
            {
                ExecuteBuild(relativeSrcPath, contentInfo, writeToDisk: true, relativeDestPath, parentContext, out var producedFileCache);
                return producedFileCache;
            },
            sharedResult => HandleSharedBuildResult(sharedResult, relativeSrcPath, relativeDestPath, buildHash, parentContext));

        return null;
    }

    private object? ExecuteBuild(
        string relativeSrcPath,
        ContentInfo contentInfo,
        bool writeToDisk,
        string relativeDstPath,
        ContentProcessorContext? parentContext,
        out IContentFileCache? resultingFileCache)
    {
        resultingFileCache = null;

        var filePath = Path.Combine(Parameters.RootedSourceDirectory, relativeSrcPath);
        var outputPath = Path.Combine(Parameters.RootedOutputDirectory, relativeDstPath).Sanitize();
        var outputDir = Path.GetDirectoryName(outputPath);

        if (string.IsNullOrWhiteSpace(outputDir))
            return null;

        if (!Directory.Exists(outputDir))
            Directory.CreateDirectory(outputDir);

        if (writeToDisk)
        {
            var fileCache = ContentCache.ReadContentFileCache(this, relativeDstPath);
            if (fileCache != null && fileCache.IsValid(this, contentInfo))
            {
                Logger.Log(LogLevel.Debug, $"Cache: Found");
                ContentCache.MarkUsed(fileCache);
                (parentContext as ContentBuilderProcessorContext)?.ContentFileCache.AddDependency(this, fileCache);
                resultingFileCache = fileCache;

                return null;
            }
        }

        if (!contentInfo.ShouldBuild)
        {
            Logger.Log(Path.GetRelativePath(Logger.LoggerRootDirectory, outputPath).Sanitize());
            if (File.Exists(outputPath))
            {
                File.Delete(outputPath);
            }
            File.Copy(filePath, outputPath);

            var fileCopyCache = ContentCache.CreateContentFileCache(this, contentInfo);
            fileCopyCache.AddDependency(this, relativeSrcPath);
            fileCopyCache.AddOutputFile(this, outputPath);
            ContentCache.WriteContentFileCache(this, relativeDstPath, fileCopyCache);
            ContentCache.MarkUsed(fileCopyCache);
            (parentContext as ContentBuilderProcessorContext)?.ContentFileCache.AddDependency(this, fileCopyCache);
            resultingFileCache = fileCopyCache;

            return null;
        }

        Logger.Log(LogLevel.Debug, $"Cache: Not Found");
        Logger.Log(LogLevel.Debug, $"Importer: {contentInfo.Importer!.GetType().Name}");
        Logger.Log(LogLevel.Debug, $"Processor: {contentInfo.Processor!.GetType().Name}");
        Logger.Log(Path.GetRelativePath(Logger.LoggerRootDirectory, outputPath).Sanitize());

        var contentFileCache = ContentCache.CreateContentFileCache(this, contentInfo);
        contentFileCache.AddDependency(this, relativeSrcPath);

        var importContext = new ContentBuilderImporterContext(this, contentFileCache);
        var importedObject = Coordinator.RunConcurrentJob(contentInfo.Importer!, () => contentInfo.Importer!.Import(filePath, importContext));

        var processorContext = new ContentBuilderProcessorContext(this, relativeSrcPath, contentInfo, contentFileCache, outputPath);
        using var _ = ContextScopeFactory.BeginContext(processorContext);
        var processedObject = Coordinator.RunConcurrentJob(contentInfo.Processor!, () => contentInfo.Processor!.Process(importedObject, processorContext));

        if (writeToDisk)
        {
            using var stream = new FileStream(outputPath, FileMode.Create, FileAccess.Write, FileShare.None);
            _compiler.Value.Compile(stream, processedObject, Parameters.Platform, Parameters.GraphicsProfile, Parameters.CompressContent, Parameters.RootedOutputDirectory, outputDir);
            contentFileCache.AddOutputFile(this, outputPath);
            ContentCache.WriteContentFileCache(this, relativeDstPath, contentFileCache);
            ContentCache.MarkUsed(contentFileCache);
        }

        (parentContext as ContentBuilderProcessorContext)?.ContentFileCache.AddDependency(this, contentFileCache);
        resultingFileCache = contentFileCache;

        return processedObject;
    }

    private void HandleSharedBuildResult(
        ContentBuildCoordinator.BuildResult sharedResult,
        string relativeSrcPath,
        string relativeDstPath,
        int buildHash,
        ContentProcessorContext? parentContext)
    {
        // A different source or different build settings targeting the same output would overwrite each other's .xnb.
        // Checked first so a failed first writer won't hide the conflict.
        if (!PathComparer.Equals(sharedResult.RelativeSourcePath, relativeSrcPath)
            || sharedResult.BuildHash != buildHash)
        {
            throw new PipelineException($"Content collision: '{relativeSrcPath}' and '{sharedResult.RelativeSourcePath}' both build to '{relativeDstPath}'.");
        }

        if (sharedResult.Failed)
        {
            throw new SkipLogException();
        }

        if (sharedResult.FileCache != null)
        {
            ContentCache.MarkUsed(sharedResult.FileCache);
            (parentContext as ContentBuilderProcessorContext)?.ContentFileCache.AddDependency(this, sharedResult.FileCache);
        }
    }

    /// <summary>
    /// Runs the <see cref="ContentBuilder"/> with the specified parameters.
    /// </summary>
    /// <param name="parameters">A <see cref="ContentBuilderParams"/> describing both the platform paramteres for the content compilation as well as the configuration of the <see cref="ContentBuilder"/> itself.</param>
    public bool Run(ContentBuilderParams parameters)
    {
        ContentBuilderHelper.LoadAssemblies();

        Parameters = parameters;
        Logger.LoggerLogLevel = Parameters.LogLevel;
        Logger.LoggerRootDirectory = Parameters.WorkingDirectory;

        if (parameters.Mode == ContentBuilderMode.None)
        {
            // This means we are just showing the help menu.
            return false;
        }

        Directory.SetCurrentDirectory(Parameters.WorkingDirectory);

        Logger.Log("Starting Content Builder");
        Logger.Indent();
        foreach (var prop in Parameters.GetType().GetProperties(BindingFlags.Public | BindingFlags.Instance))
        {
            if (prop.GetValue(Parameters) is IList list)
            {
                Logger.Log(LogLevel.Debug, $"{prop.Name}:");
                foreach (var item in list)
                {
                    Logger.Log(LogLevel.Debug, $"- {item}");
                }
            }
            else
            {
                Logger.Log(LogLevel.Debug, $"{prop.Name}: {prop.GetValue(Parameters)}");
            }
        }
        Logger.Unindent();

        ContentCache.LoadCache(this);

        // If we're rebuilding then clear all previously
        // built content which will force a rebuild.
        if (Parameters.Rebuild)
            ContentCache.CleanCache(this);

        FailedToBuild = 0;
        SucceededToBuild = 0;
        _content.Clear();
        _outputContent.Clear();

        var contentCollection = GetContentCollection();
        ScanFiles(contentCollection, Parameters.RootedSourceDirectory);

        switch (Parameters.Mode)
        {
            case ContentBuilderMode.Builder:
                return RunBuild();
            case ContentBuilderMode.Server:
                RunServer();
                break;
        }

        return true;
    }

    /// <summary>
    /// A helper method to run the <see cref="ContentBuilder"/> with the passed <see cref="ContentBuilderParams"/> from the entry point args.
    /// </summary>
    /// <param name="args">An array of string to be deserialized into <see cref="ContentBuilderParams"/>.</param>
    public void Run(string[] args) => Run(ContentBuilderParams.Parse(args));

    private void ScanFiles(IContentCollection contentCollection, string directory)
    {
        foreach (var dir in Directory.GetDirectories(directory))
        {
            if (Path.GetFileName(dir).StartsWith('.'))
                continue;

            ScanFiles(contentCollection, dir);
        }

        foreach (var filePath in Directory.GetFiles(directory))
        {
            if (Path.GetFileName(filePath).StartsWith('.'))
                continue;

            var relativeSrcPath = Path.GetRelativePath(Parameters.RootedSourceDirectory, filePath);
            relativeSrcPath = relativeSrcPath.Sanitize();
            if (contentCollection.GetContentInfo(relativeSrcPath, out List<ContentInfo> contentInfos) && contentInfos.Count > 0)
            {
                List<ContentInfo> validContentInfos = [];
                foreach (var contentInfo in contentInfos)
                {
                    var outputPath = Path.Combine(contentInfo.ContentRoot,
                        relativeSrcPath.GetDestinationPath(contentInfo.ShouldBuild, contentInfo.GetOutputPath)).Sanitize();

                    if (_outputContent.TryGetValue(outputPath, out var existingSrcPath))
                    {
                        Logger.PushFile(filePath);
                        Logger.Log(LogLevel.Error, $"Content collision: '{relativeSrcPath}' and '{existingSrcPath}' both build to '{outputPath}'.");
                        Logger.PopFile();

                        Interlocked.Increment(ref _failedToBuild);

                        continue;
                    }

                    _outputContent[outputPath] = relativeSrcPath;
                    validContentInfos.Add(contentInfo);
                }

                if (validContentInfos.Count > 0)
                {
                    _content[relativeSrcPath] = validContentInfos;
                }
            }
        }
    }

    private bool RunBuild()
    {
        var contentToBuild = new List<(string RelativeSrcPath, ContentInfo ContentInfo)>();
        foreach (var pair in _content)
        {
            foreach (var contentInfo in pair.Value)
            {
                contentToBuild.Add((pair.Key, contentInfo));
            }
        }

        // Registered after LoadCache, so an early interrupt can't overwrite the cache file with an empty cache.
        using var interruptCacheFlush = new InterruptCacheFlush(this);
        try
        {
            Coordinator.RunBatch(contentToBuild, Parameters.MaxDegreeOfParallelism, item =>
            {
                BuildAndWriteContent(item.RelativeSrcPath, item.ContentInfo);
            });

            // Skipped if the batch throws, since content that was never visited would look unused and get deleted.
            if (!Parameters.SkipClean && FailedToBuild == 0)
            {
                ContentCache.CleanCache(this);
            }
        }
        finally
        {
            ContentCache.FlushCache(this);
        }

        Logger.Log("Content Builder Finished");
        Logger.Indent();
        Logger.Log($"{SucceededToBuild} succeeded, {FailedToBuild} failed");
        Logger.Unindent();

        return FailedToBuild == 0;
    }

    /// <summary>
    /// Saves the content cache when the build is interrupted. Only content that has finished building is in the cache,
    /// so this is safe to call while other content is still building.
    /// </summary>
    internal void FlushCacheOnInterrupt()
    {
        try
        {
            Logger.Log(LogLevel.Warning, "Build interrupted, saving the content cache.");
            ContentCache.FlushCache(this);
        }
        catch (Exception ex)
        {
            Logger.Log(LogLevel.Error, $"Failed to save the content cache: {ex}");
        }
    }

    private void RunServer()
    {
        Console.CancelKeyPress += delegate
        {
            foreach (var server in Parameters.Servers)
            {
                server.StopListening();
            }

            // We don't want to call CleanCache in server mode as we don't go through all the files!
            ContentCache.FlushCache(this);
        };

        foreach (var server in Parameters.Servers)
        {
            server.Logger = Logger;
            server.ContentRequested += ServerContentRequested;
            server.StartListening();
        }

        while (true)
        {
            ContentRequest? request = null;

            lock (_contentRequestQueue)
            {
                if (_contentRequestQueue.Count > 0)
                {
                    request = _contentRequestQueue.Dequeue();
                }
            }

            if (request != null)
            {
                BuildAndWriteContent(request.InputPath, request.ContentInfo);
                request.Args.FilePath = Path.Combine(Parameters.RootedOutputDirectory, Path.Combine(request.ContentInfo.ContentRoot, request.InputPath.GetDestinationPath(request.ContentInfo.ShouldBuild, request.ContentInfo.GetOutputPath))).Sanitize();
                request.Server.NotifyContentRequestCompiled();
            }
            else
            {
                lock (_contentRequestLock)
                {
                    Monitor.Wait(_contentRequestLock);
                }
            }
        }
    }

    private void ServerContentRequested(object? server, ContentRequestedArgs args)
    {
        if (server is not ContentServer contentServer)
        {
            return;
        }

        var outputPath = args.ContentPath.Sanitize();
        if (_outputContent.TryGetValue(outputPath, out var inputPath))
        {
            if (_content.TryGetValue(inputPath, out List<ContentInfo>? contentInfos))
            {
                foreach (var contentInfo in contentInfos)
                {
                    var finalOutputPath = Path.Combine(contentInfo.ContentRoot, inputPath.GetDestinationPath(contentInfo.ShouldBuild, contentInfo.GetOutputPath)).Sanitize();
                    if (!PathComparer.Equals(finalOutputPath, outputPath))
                    {
                        continue;
                    }

                    if (ContentCache.ReadContentFileCache(this, outputPath) is ContentFileCache fileCache && fileCache.IsValid(this, contentInfo))
                    {
                        // we've already found a valid cached version of content, so no need for any compilation here
                        args.FilePath = Path.Combine(Parameters.RootedOutputDirectory, outputPath);
                        return;
                    }

                    args.CompilationStarted = true;
                    lock (_contentRequestQueue)
                    {
                        _contentRequestQueue.Enqueue(new ContentRequest
                        {
                            InputPath = inputPath,
                            ContentInfo = contentInfo,
                            Server = contentServer,
                            Args = args
                        });
                        lock (_contentRequestLock)
                        {
                            Monitor.Pulse(_contentRequestLock);
                        }
                    }
                }
            }
        }
    }
}
