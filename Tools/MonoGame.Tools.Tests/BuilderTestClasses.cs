using Microsoft.Xna.Framework.Content;
using Microsoft.Xna.Framework.Content.Pipeline;
using Microsoft.Xna.Framework.Content.Pipeline.Processors;
using MonoGame.Framework.Content.Pipeline.Builder;
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Threading;
using System.Threading.Tasks;

namespace MonoGame.Tests.ContentPipeline;

public class SharedNode
{
    public string Label { get; set; } = string.Empty;
}

public class TestContent
{
    public int Id { get; set; }

    public string Title { get; set; } = string.Empty;

    public List<int> Values { get; set; } = [];

    [ContentSerializer(SharedResource = true)]
    public SharedNode SharedChild { get; set; }
}

internal sealed class TempWorkspace : IDisposable
{
    private readonly string _originalWorkingDirectory;
    public string RootDirectory { get; }
    public string SourceDirectory { get; }
    public string OutputDirectory { get; }
    public string IntermediateDirectory { get; }

    public TempWorkspace()
    {
        _originalWorkingDirectory = Directory.GetCurrentDirectory();

        RootDirectory = Path.Combine(Path.GetTempPath(), $"mg_builder_test_{Guid.NewGuid():N}");
        SourceDirectory = Path.Combine(RootDirectory, "Content");
        OutputDirectory = Path.Combine(RootDirectory, "bin", "Content");
        IntermediateDirectory = Path.Combine(RootDirectory, "obj", "Content");

        Directory.CreateDirectory(SourceDirectory);
        Directory.CreateDirectory(OutputDirectory);
        Directory.CreateDirectory(IntermediateDirectory);
    }

    public string WriteSourceFile(string relativePath, string content)
    {
        var fullPath = Path.Combine(SourceDirectory, relativePath);

        Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
        File.WriteAllText(fullPath, content);

        return fullPath;
    }

    public bool RunBuilder(ContentBuilder builder, int maxDegreeOfParallelism, bool rebuild = false)
    {
        try
        {
            var parameters = new ContentBuilderParams
            {
                Mode = ContentBuilderMode.Builder,
                WorkingDirectory = RootDirectory,
                SourceDirectory = "Content",
                OutputDirectory = "bin/Content",
                IntermediateDirectory = "obj/Content",
                MaxDegreeOfParallelism = maxDegreeOfParallelism,
                Rebuild = rebuild,
                LogLevel = LogLevel.Error,
            };

            return builder.Run(parameters);
        }
        finally
        {
            Directory.SetCurrentDirectory(_originalWorkingDirectory);
        }
    }

    public void Dispose()
    {
        Directory.SetCurrentDirectory(_originalWorkingDirectory);

        try
        {
            if (Directory.Exists(RootDirectory))
            {
                Directory.Delete(RootDirectory, recursive: true);
            }
        }
        catch
        {
            // Ignore transient cleanup errors in temp folder.
        }
    }
}

internal sealed class TestContentBuilder(Func<IContentCollection> factory) : ContentBuilder
{
    public override IContentCollection GetContentCollection() => factory();
}

/// <summary>
/// Throws when the second file starts building, standing in for an unexpected exception that escapes the build batch.
/// </summary>
internal sealed class ThrowOnSecondFileLogger : TestContentBuildLogger
{
    private int _pushedFiles;

    public override void PushFile(string filename)
    {
        if (Interlocked.Increment(ref _pushedFiles) == 2)
        {
            throw new InvalidOperationException("Simulated unexpected failure.");
        }

        base.PushFile(filename);
    }
}

public sealed class TextContent(string text, ContentIdentity identity) : ContentItem
{
    public string Text { get; } = text;

    public ContentIdentity ContentIdentity { get; } = identity;
}

[ContentImporter([".txt"], DisplayName = "Test Text Importer")]
public class TextImporter : ContentImporter<TextContent>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public override TextContent Import(string filename, ContentImporterContext context)
    {
        var text = File.ReadAllText(filename);

        return new TextContent(text, new ContentIdentity(filename));
    }
}

[ContentProcessor(DisplayName = "Test Text Processor")]
public class TextProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    private static int _processCount;
    public static int ProcessCount => Volatile.Read(ref _processCount);

    public static void Reset() => Interlocked.Exchange(ref _processCount, 0);

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        Thread.Sleep(30);
        Interlocked.Increment(ref _processCount);

        return $"PROCESSED: {input.Text}";
    }
}

[ContentProcessor(DisplayName = "Parent Processor")]
public class ParentProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    private static int _processCount;
    public static int ProcessCount => Volatile.Read(ref _processCount);

    public static void Reset() => Interlocked.Exchange(ref _processCount, 0);

    public string ChildRelativePath { get; set; } = string.Empty;
    public string AssetName { get; set; }

    public ParentProcessor()
    {
    }

    public ParentProcessor(string childRelativePath, string assetName)
    {
        ChildRelativePath = childRelativePath;
        AssetName = assetName;
    }

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        Interlocked.Increment(ref _processCount);
        var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
        var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
        var builtRef = context.BuildAsset<TextContent, string>(
            extRef,
            new TextImporter(),
            new TextProcessor(),
            AssetName);

        return $"{input.Text}=>{builtRef.Filename}";
    }
}

[ContentProcessor(DisplayName = "Failing Processor")]
public class FailingProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    private static int _attemptCount;
    public static int AttemptCount => Volatile.Read(ref _attemptCount);

    public static void Reset() => Interlocked.Exchange(ref _attemptCount, 0);

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        Thread.Sleep(25);
        Interlocked.Increment(ref _attemptCount);

        throw new InvalidContentException("Simulated build failure.");
    }
}

[ContentProcessor(DisplayName = "Failing Parent Processor")]
public class FailingParentProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public string ChildRelativePath { get; set; } = string.Empty;

    public FailingParentProcessor()
    {
    }

    public FailingParentProcessor(string childRelativePath)
    {
        ChildRelativePath = childRelativePath;
    }

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
        var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
        context.BuildAsset<TextContent, string>(
            extRef,
            new TextImporter(),
            new FailingProcessor());

        return input.Text;
    }
}

[ContentProcessor(DisplayName = "Loading Parent Processor")]
public class LoadingParentProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public static string LastLoadedChildValue;
    public string ChildRelativePath { get; set; } = string.Empty;

    public LoadingParentProcessor()
    {
    }

    public LoadingParentProcessor(string childRelativePath)
    {
        ChildRelativePath = childRelativePath;
    }

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
        var externalReference = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
        var loaded = context.BuildAndLoadAsset<TextContent, string>(
            externalReference,
            new TextImporter(),
            new TextProcessor());

        LastLoadedChildValue = loaded;

        return $"{input.Text}:{loaded}";
    }
}

[ContentImporter([".txt"], DisplayName = "Stateful Test Importer")]
public class StatefulTestImporter : ContentImporter<TextContent>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public static readonly IReadOnlyList<string> TagsToUse = [ "tag1", "tag2" ];
    public static int MismatchCount;
    private string _transientFileMarker;

    public string Prefix { get; set; } = string.Empty;

    public List<string> Tags { get; internal set; } = [];

    public override TextContent Import(string filename, ContentImporterContext context)
    {
        _transientFileMarker = filename;

        Thread.Sleep(16);

        if (_transientFileMarker != filename
            || Tags.Count != 2
            || Tags[0] != TagsToUse[0]
            || Tags[1] != TagsToUse[1])
        {
            Interlocked.Increment(ref MismatchCount);
        }

        var text = File.ReadAllText(filename);

        return new TextContent($"{Prefix}:{text}", new ContentIdentity(filename));
    }
}

[ContentProcessor(DisplayName = "Stateful Test Processor")]
public class StatefulTestProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public static readonly string KeyToUse = "KeyA";
    public static readonly string ValueToUse = "ValA";
    private static int _processCount;
    public static int ProcessCount => Volatile.Read(ref _processCount);

    public static void ResetCount() => Interlocked.Exchange(ref _processCount, 0);

    public static int MismatchCount;
    private string _transientPayloadMarker;

    public string Suffix { get; set; } = string.Empty;

    public Dictionary<string, string> Metadata { get; } = [];

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        Interlocked.Increment(ref _processCount);
        _transientPayloadMarker = input.Text;

        Thread.Sleep(15);

        if (_transientPayloadMarker != input.Text
            || !Metadata.TryGetValue(KeyToUse, out var val)
            || val != ValueToUse)
        {
            Interlocked.Increment(ref MismatchCount);
        }

        return $"{input.Text}:{Suffix}";
    }
}


public static class ConcurrencyProbe
{
    private sealed class TypeCounter
    {
        public int Active;
        public int Peak;
        public int LimitOneActive;
        public int OverlapWithLimitOneCount;
    }

    private static readonly System.Collections.Concurrent.ConcurrentDictionary<Type, TypeCounter> Counters = new();

    public static void Reset()
    {
        Counters.Clear();
    }

    public static int GetPeak(Type type)
    {
        if (Counters.TryGetValue(type, out var counter))
        {
            return Volatile.Read(ref counter.Peak);
        }

        return 0;
    }

    public static int GetOverlapWithLimitOneCount(Type type)
    {
        if (Counters.TryGetValue(type, out var counter))
        {
            return Volatile.Read(ref counter.OverlapWithLimitOneCount);
        }

        return 0;
    }

    public static void Enter(Type type, bool isLimitOne = false)
    {
        var counter = Counters.GetOrAdd(type, static _ => new TypeCounter());
        if (isLimitOne)
        {
            Interlocked.Increment(ref counter.LimitOneActive);
        }

        var active = Interlocked.Increment(ref counter.Active);
        if (active > 1 && Volatile.Read(ref counter.LimitOneActive) > 0)
        {
            Interlocked.Increment(ref counter.OverlapWithLimitOneCount);
        }

        while (true)
        {
            var currentPeak = Volatile.Read(ref counter.Peak);
            if (active <= currentPeak)
            {
                break;
            }

            if (Interlocked.CompareExchange(ref counter.Peak, active, currentPeak) == currentPeak)
            {
                break;
            }
        }
    }

    public static void Exit(Type type, bool isLimitOne = false)
    {
        if (Counters.TryGetValue(type, out var counter))
        {
            Interlocked.Decrement(ref counter.Active);
            if (isLimitOne)
            {
                Interlocked.Decrement(ref counter.LimitOneActive);
            }
        }
    }

    public static T Execute<T>(Type type, Func<T> action, bool isLimitOne = false)
    {
        Enter(type, isLimitOne);
        try
        {
            return action();
        }
        finally
        {
            Exit(type, isLimitOne);
        }
    }

    public static T PauseDuring<T>(Type type, Func<T> nestedAction, bool isLimitOne = false)
    {
        Exit(type, isLimitOne);
        try
        {
            return nestedAction();
        }
        finally
        {
            Enter(type, isLimitOne);
        }
    }
}

[ContentImporter(".txt", DisplayName = "Default Limited Importer")]
public class DefaultLimitedImporter : ContentImporter<TextContent>
{
    public override TextContent Import(string filename, ContentImporterContext context)
    {
        return ConcurrencyProbe.Execute(typeof(DefaultLimitedImporter), () =>
        {
            Thread.Sleep(25);
            var text = File.ReadAllText(filename);
            return new TextContent(text, new ContentIdentity(filename));
        });
    }
}

[ContentProcessor(DisplayName = "Default Limited Processor")]
public class DefaultLimitedProcessor : ContentProcessor<TextContent, string>
{
    public int SleepMs { get; set; } = 25;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        var isLimitOne = ConcurrencyLimit == 1;
        return ConcurrencyProbe.Execute(
            typeof(DefaultLimitedProcessor),
            () =>
            {
                Thread.Sleep(SleepMs);
                return $"LIMITED:{input.Text}";
            },
            isLimitOne);
    }
}

[ContentProcessor(DisplayName = "Getter-Only Locked Processor")]
public class GetterOnlyLockedProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit => 1;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        return ConcurrencyProbe.Execute(typeof(GetterOnlyLockedProcessor), () =>
        {
            Thread.Sleep(25);

            return $"LOCKED:{input.Text}";
        });
    }
}

[ContentImporter(".txt", DisplayName = "Signaling Text Importer")]
public class SignalingTextImporter : ContentImporter<TextContent>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public static ManualResetEventSlim ImportedSignal;

    public override TextContent Import(string filename, ContentImporterContext context)
    {
        ImportedSignal?.Set();
        var text = File.ReadAllText(filename);

        return new TextContent(text, new ContentIdentity(filename));
    }
}

[ContentProcessor(DisplayName = "Shared Child Prefab Processor")]
public class SharedChildPrefabProcessor : ContentProcessor<TextContent, string>
{
    public static ManualResetEventSlim TopLevelEnteredSignal;
    public static ManualResetEventSlim ProceedToBuildChildSignal;

    public string ChildRelativePath { get; set; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        return ConcurrencyProbe.Execute(typeof(SharedChildPrefabProcessor), () =>
        {
            if (!string.IsNullOrEmpty(ChildRelativePath))
            {
                TopLevelEnteredSignal?.Set();
                ProceedToBuildChildSignal?.Wait(TimeSpan.FromSeconds(3));

                var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
                var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
                var built = ConcurrencyProbe.PauseDuring(
                    typeof(SharedChildPrefabProcessor),
                    () => context.BuildAsset<TextContent, string>(
                        extRef,
                        new SignalingTextImporter(),
                        new SharedChildPrefabProcessor(),
                        assetName: "shared_sub_out"));

                Thread.Sleep(20);

                return $"PREFAB:{input.Text}=>{built.Filename}";
            }

            Thread.Sleep(25);

            return $"PREFAB_LEAF:{input.Text}";
        });
    }
}

[ContentProcessor(DisplayName = "Shared Child Scene Processor")]
public class SharedChildSceneProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public string ChildRelativePath { get; set; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        SharedChildPrefabProcessor.TopLevelEnteredSignal?.Wait(TimeSpan.FromSeconds(3));
        var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
        var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
        var built = context.BuildAsset<TextContent, string>(
            extRef,
            new SignalingTextImporter(),
            new SharedChildPrefabProcessor(),
            assetName: "shared_sub_out");

        return $"SCENE:{input.Text}=>{built.Filename}";
    }
}

[ContentProcessor(DisplayName = "Cross Cycle Processor A")]
public class CrossCycleProcessorA : ContentProcessor<TextContent, string>
{
    public static ManualResetEventSlim EnteredASignal;
    public static ManualResetEventSlim EnteredBSignal;

    public bool UseConvert { get; set; }
    public string ChildRelativePath { get; set; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        return ConcurrencyProbe.Execute(typeof(CrossCycleProcessorA), () =>
        {
            if (UseConvert)
            {
                EnteredASignal?.Set();
                EnteredBSignal?.Wait(TimeSpan.FromSeconds(3));
                var converted = ConcurrencyProbe.PauseDuring(
                    typeof(CrossCycleProcessorA),
                    () => context.Convert<TextContent, string>(input, new CrossCycleProcessorB()));

                Thread.Sleep(15);

                return $"A({converted})";
            }

            if (!string.IsNullOrEmpty(ChildRelativePath))
            {
                EnteredASignal?.Set();
                EnteredBSignal?.Wait(TimeSpan.FromSeconds(3));
                var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
                var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
                var built = ConcurrencyProbe.PauseDuring(
                    typeof(CrossCycleProcessorA),
                    () => context.BuildAsset<TextContent, string>(
                        extRef,
                        new TextImporter(),
                        new CrossCycleProcessorB(),
                        assetName: "cross_child_b"));

                Thread.Sleep(15);

                return $"A=>{built.Filename}";
            }

            Thread.Sleep(15);

            return $"A_LEAF:{input.Text}";
        });
    }
}

[ContentProcessor(DisplayName = "Cross Cycle Processor B")]
public class CrossCycleProcessorB : ContentProcessor<TextContent, string>
{
    public bool UseConvert { get; set; }
    public string ChildRelativePath { get; set; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        return ConcurrencyProbe.Execute(typeof(CrossCycleProcessorB), () =>
        {
            if (UseConvert)
            {
                CrossCycleProcessorA.EnteredBSignal?.Set();
                CrossCycleProcessorA.EnteredASignal?.Wait(TimeSpan.FromSeconds(3));
                var converted = ConcurrencyProbe.PauseDuring(
                    typeof(CrossCycleProcessorB),
                    () => context.Convert<TextContent, string>(input, new CrossCycleProcessorA()));

                Thread.Sleep(15);

                return $"B({converted})";
            }

            if (!string.IsNullOrEmpty(ChildRelativePath))
            {
                CrossCycleProcessorA.EnteredBSignal?.Set();
                CrossCycleProcessorA.EnteredASignal?.Wait(TimeSpan.FromSeconds(3));
                var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
                var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
                var built = ConcurrencyProbe.PauseDuring(
                    typeof(CrossCycleProcessorB),
                    () => context.BuildAsset<TextContent, string>(
                        extRef,
                        new TextImporter(),
                        new CrossCycleProcessorA(),
                        assetName: "cross_child_a"));

                Thread.Sleep(15);

                return $"B=>{built.Filename}";
            }

            Thread.Sleep(15);

            return $"B_LEAF:{input.Text}";
        });
    }
}

[ContentProcessor(DisplayName = "Three Thread Cycle Pool A Processor")]
public class ThreeThreadPoolAProcessor : ContentProcessor<TextContent, string>
{
    public static ManualResetEventSlim HoldASignal;
    public static ManualResetEventSlim BothBWaitingOnASignal;

    public string ChildRelativePath { get; set; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        return ConcurrencyProbe.Execute(typeof(ThreeThreadPoolAProcessor), () =>
        {
            if (!string.IsNullOrEmpty(ChildRelativePath))
            {
                HoldASignal?.Set();
                BothBWaitingOnASignal?.Wait(TimeSpan.FromSeconds(3));
                var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
                var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
                var built = ConcurrencyProbe.PauseDuring(
                    typeof(ThreeThreadPoolAProcessor),
                    () => context.BuildAsset<TextContent, string>(
                        extRef,
                        new SignalingTextImporter(),
                        new ThreeThreadPoolBProcessor(),
                        assetName: "shared_b_child"));

                Thread.Sleep(20);

                return $"POOL_A_TOP:{built.Filename}";
            }

            Thread.Sleep(30);

            return $"POOL_A_INNER:{input.Text}";
        });
    }
}

[ContentProcessor(DisplayName = "Three Thread Cycle Pool B Processor")]
public class ThreeThreadPoolBProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 2;

    public static int EnteredBCount;
    public static ManualResetEventSlim BothEnteredBSignal;

    public bool ConvertToA { get; set; }
    public int SleepBeforeExitMs { get; set; }

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        return ConcurrencyProbe.Execute(typeof(ThreeThreadPoolBProcessor), () =>
        {
            if (ConvertToA)
            {
                ThreeThreadPoolAProcessor.HoldASignal?.Wait(TimeSpan.FromSeconds(3));
                if (Interlocked.Increment(ref EnteredBCount) == 2)
                {
                    BothEnteredBSignal?.Set();
                }

                BothEnteredBSignal?.Wait(TimeSpan.FromSeconds(3));
                var converted = ConcurrencyProbe.PauseDuring(
                    typeof(ThreeThreadPoolBProcessor),
                    () => context.Convert<TextContent, string>(input, new ThreeThreadPoolAProcessor()));
                Thread.Sleep(15);
                return $"POOL_B_CONV:{converted}";
            }

            if (SleepBeforeExitMs > 0)
            {
                Thread.Sleep(SleepBeforeExitMs);
            }
            else
            {
                Thread.Sleep(15);
            }

            return $"POOL_B_LEAF:{input.Text}";
        });
    }
}

[ContentProcessor(DisplayName = "Shared Child Scene Processor To Pool B")]
public class SharedChildSceneProcessorToPoolB : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public string ChildRelativePath { get; set; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        ThreeThreadPoolBProcessor.BothEnteredBSignal?.Wait(TimeSpan.FromSeconds(3));
        var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
        var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
        var built = context.BuildAsset<TextContent, string>(
            extRef,
            new SignalingTextImporter(),
            new ThreeThreadPoolBProcessor(),
            assetName: "shared_b_child");

        return $"SCENE_B:{built.Filename}";
    }
}

[ContentProcessor(DisplayName = "Fan Out Limited Processor")]
public class FanOutLimitedProcessor : ContentProcessor<TextContent, string>
{
    public static Task<string> FireAndForgetTask;
    public static ManualResetEventSlim ParentExitedSignal;
    public static ManualResetEventSlim SiblingHoldingSignal;

    public int Mode { get; set; }

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        if (Mode == 0)
        {
            return ConcurrencyProbe.Execute(typeof(FanOutLimitedProcessor), () =>
            {
                Thread.Sleep(20);

                return $"FAN_LEAF:{input.Text}";
            });
        }

        if (Mode == 1)
        {
            var singleResult = Task.Run(() =>
                context.Convert<TextContent, string>(input, new FanOutLimitedProcessor { Mode = 0 }))
                .GetAwaiter()
                .GetResult();

            var items = new[] { "p1", "p2", "p3", "p4" };
            Parallel.ForEach(items, item =>
            {
                context.Convert<TextContent, string>(
                    new TextContent(item, input.ContentIdentity),
                    new FanOutLimitedProcessor { Mode = 0 });
            });

            return $"FAN_DONE:{singleResult}";
        }

        if (Mode == 2)
        {
            FireAndForgetTask = Task.Run(() =>
            {
                ParentExitedSignal?.Wait(TimeSpan.FromSeconds(3));

                return context.Convert<TextContent, string>(input, new FanOutLimitedProcessor { Mode = 0 });
            });

            return $"FAN_STARTED:{input.Text}";
        }

        if (Mode == 3)
        {
            return ConcurrencyProbe.Execute(typeof(FanOutLimitedProcessor), () =>
            {
                SiblingHoldingSignal?.Set();

                Thread.Sleep(120);

                return $"FAN_SIBLING:{input.Text}";
            });
        }

        return input.Text;
    }
}

[ContentProcessor(DisplayName = "Uncontended Nesting Prefab Processor")]
public class UncontendedNestingPrefabProcessor : ContentProcessor<TextContent, string>
{
    private static int _activeTotal;
    public static int OverlapDetectedCount;

    public string ChildRelativePath { get; set; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        var current = Interlocked.Increment(ref _activeTotal);
        if (current > 1)
        {
            Interlocked.Increment(ref OverlapDetectedCount);
        }

        try
        {
            if (!string.IsNullOrEmpty(ChildRelativePath))
            {
                var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
                var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
                var built = context.BuildAsset<TextContent, string>(
                    extRef,
                    new TextImporter(),
                    new DefaultLimitedProcessor { ConcurrencyLimit = 0, SleepMs = 60 },
                    assetName: "uncontended_child_out");

                Thread.Sleep(20);

                return $"NESTED:{built.Filename}";
            }

            Thread.Sleep(25);

            return $"OTHER:{input.Text}";
        }
        finally
        {
            Interlocked.Decrement(ref _activeTotal);
        }
    }
}

[ContentProcessor(DisplayName = "Limit Two Pool Processor")]
public class LimitTwoPoolProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 2;

    private static int _allocatedActive;
    private static int _peakAllocated;
    public static int PeakAllocatedInstances => Volatile.Read(ref _peakAllocated);

    public string ChildRelativePath { get; set; } = string.Empty;
    public int RunningSleepMs { get; set; }

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        var allocated = Interlocked.Increment(ref _allocatedActive);
        while (true)
        {
            var prev = Volatile.Read(ref _peakAllocated);
            if (allocated <= prev || Interlocked.CompareExchange(ref _peakAllocated, allocated, prev) == prev)
            {
                break;
            }
        }

        try
        {
            return ConcurrencyProbe.Execute(typeof(LimitTwoPoolProcessor), () =>
            {
                if (!string.IsNullOrEmpty(ChildRelativePath))
                {
                    SignalingTextImporter.ImportedSignal?.Wait(TimeSpan.FromSeconds(3));
                    var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
                    var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
                    var built = ConcurrencyProbe.PauseDuring(
                        typeof(LimitTwoPoolProcessor),
                        () => context.BuildAsset<TextContent, string>(
                            extRef,
                            new SignalingTextImporter(),
                            new LimitTwoPoolProcessor(),
                            assetName: "limit2_shared_out"));

                    return $"L2_PARENT:{built.Filename}";
                }

                Thread.Sleep(RunningSleepMs > 0 ? RunningSleepMs : 20);

                return $"L2_LEAF:{input.Text}";
            });
        }
        finally
        {
            Interlocked.Decrement(ref _allocatedActive);
        }
    }
}

[ContentProcessor(DisplayName = "Limit Two Scene Processor")]
public class LimitTwoSceneProcessor : ContentProcessor<TextContent, string>
{
    public override ushort ConcurrencyLimit { get; set; } = 0;

    public string ChildRelativePath { get; set; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        var fullChildPath = Path.Combine(context.ProjectDirectory, ChildRelativePath);
        var extRef = new ExternalReference<TextContent>(fullChildPath, input.ContentIdentity);
        var built = context.BuildAsset<TextContent, string>(
            extRef,
            new SignalingTextImporter(),
            new LimitTwoPoolProcessor(),
            assetName: "limit2_shared_out");

        return $"L2_SCENE:{built.Filename}";
    }
}

[ContentImporter(".txt", DisplayName = "Scripted Test Importer")]
public class ScriptedImporter : ContentImporter<TextContent>
{
    public static readonly ConcurrentDictionary<string, Action<string>> OnImport = new();

    public override ushort ConcurrencyLimit { get; set; } = 0;

    public string Script { get; set; } = string.Empty;

    public override TextContent Import(string filename, ContentImporterContext context)
    {
        if (!string.IsNullOrEmpty(Script) && OnImport.TryGetValue(Script, out var callback))
        {
            callback(filename);
        }

        var text = File.ReadAllText(filename);

        return new TextContent(text, new ContentIdentity(filename));
    }
}

[ContentProcessor(DisplayName = "Scripted Test Processor")]
public class ScriptedProcessor : ContentProcessor<TextContent, string>
{
    public static readonly ConcurrentDictionary<string, Func<TextContent, ContentProcessorContext, string>> Scripts = new();

    public string Script { get; init; } = string.Empty;

    public override string Process(TextContent input, ContentProcessorContext context)
    {
        return Scripts[Script](input, context);
    }
}

[ContentProcessor(DisplayName = "Scripted Pool A Processor")]
public sealed class ScriptedPoolAProcessor : ScriptedProcessor
{
}

[ContentProcessor(DisplayName = "Scripted Pool B Processor")]
public sealed class ScriptedPoolBProcessor : ScriptedProcessor
{
    public override ushort ConcurrencyLimit { get; set; } = 2;
}

[ContentImporter(".xml", DisplayName = "Unopted Xml Importer Subclass")]
public class UnoptedXmlImporterSubclass : XmlImporter
{
    public override object Import(string filename, ContentImporterContext context)
    {
        var isLimitOne = ConcurrencyLimit == 1;
        return ConcurrencyProbe.Execute(
            typeof(UnoptedXmlImporterSubclass),
            () =>
            {
                Thread.Sleep(25);
                return base.Import(filename, context);
            },
            isLimitOne);
    }
}

[ContentImporter(".fbx", DisplayName = "Unopted OpenAsset Importer Subclass")]
public class UnoptedOpenAssetImporterSubclass : OpenAssetImporter
{
}

[ContentProcessor(DisplayName = "Unopted Model Processor Subclass")]
public class UnoptedModelProcessorSubclass : ModelProcessor
{
}

[ContentProcessor(DisplayName = "Unopted PassThrough Processor Subclass")]
public class UnoptedPassThroughProcessorSubclass : PassThroughProcessor
{
    public override object Process(object input, ContentProcessorContext context)
    {
        var isLimitOne = ConcurrencyLimit == 1;
        return ConcurrencyProbe.Execute(
            typeof(UnoptedPassThroughProcessorSubclass),
            () =>
            {
                Thread.Sleep(25);
                return base.Process(input, context);
            },
            isLimitOne);
    }
}

[ContentProcessor(DisplayName = "Property Opt-In PassThrough Processor Subclass")]
public class PropertyOptInPassThroughProcessorSubclass : PassThroughProcessor
{
    public override ushort ConcurrencyLimit { get; set; } = 2;
}

[ContentProcessor(DisplayName = "Constructor Opt-In PassThrough Processor Subclass")]
public class CtorOptInPassThroughProcessorSubclass : PassThroughProcessor
{
    public CtorOptInPassThroughProcessorSubclass()
    {
        ConcurrencyLimit = 0;
    }
}
