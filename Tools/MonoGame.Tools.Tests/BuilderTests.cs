// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using Microsoft.Xna.Framework.Content.Pipeline;
using Microsoft.Xna.Framework.Content.Pipeline.Processors;
using Microsoft.Xna.Framework.Content.Pipeline.Serialization.Compiler;
using MonoGame.Framework.Content.Pipeline.Builder;
using NUnit.Framework;
using System;
using System.Collections.Generic;
using System.IO;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;

namespace MonoGame.Tests.ContentPipeline
{
    [TestFixture]
    public class BuilderTest
    {
        string MakePath(string path, string append = null)
        {
            if (append != null)
                path = Path.Combine(path, append);

            return FileHelper.NormalizeDirectorySeparators(path);
        }

        [Test]
        public void CommandLineParserTests()
        {
            var args = ContentBuilderParams.Parse(null);
            Assert.AreEqual(ContentBuilderMode.None, args.Mode);

            args = ContentBuilderParams.Parse("");
            Assert.AreEqual(ContentBuilderMode.None, args.Mode);

            args = ContentBuilderParams.Parse("build");
            Assert.AreEqual(ContentBuilderMode.Builder, args.Mode);
            Assert.AreEqual(TargetPlatform.DesktopGL, args.Platform);
            Assert.AreEqual(false, args.CompressContent);
            Assert.AreEqual(false, args.SkipClean);
            Assert.IsTrue(Path.IsPathRooted(args.WorkingDirectory));
            Assert.AreEqual(Directory.GetCurrentDirectory(), args.WorkingDirectory);
            Assert.AreEqual("Content", args.SourceDirectory);
            Assert.AreEqual(MakePath(Directory.GetCurrentDirectory(), "Content"), args.RootedSourceDirectory);
            Assert.AreEqual(MakePath("bin/Content"), args.OutputDirectory);
            Assert.AreEqual(MakePath(Directory.GetCurrentDirectory(), "bin\\Content"), args.RootedOutputDirectory);
            Assert.AreEqual(MakePath("obj/Content"), args.IntermediateDirectory);
            Assert.AreEqual(MakePath(Directory.GetCurrentDirectory(), "obj\\Content"), args.RootedIntermediateDirectory);
            Assert.AreEqual(Environment.ProcessorCount, args.MaxDegreeOfParallelism);

            args = ContentBuilderParams.Parse("build", "-s", "C:/This/Does/Not/Exist");
            Assert.AreEqual(MakePath("C:/This/Does/Not/Exist"), args.SourceDirectory);

            args = ContentBuilderParams.Parse(
                "build",
                "-s", MakePath(Directory.GetCurrentDirectory(), "../Some/Folder"),
                "-o", MakePath(Directory.GetCurrentDirectory(), "Other/Folder"),
                "-i", MakePath(Directory.GetCurrentDirectory(), "Folder")
            );
            Assert.AreEqual(MakePath("../Some/Folder"), args.SourceDirectory);
            Assert.AreEqual(MakePath("Other/Folder"), args.OutputDirectory);
            Assert.AreEqual("Folder", args.IntermediateDirectory);

            args = ContentBuilderParams.Parse("build", "-m", "77");
            Assert.AreEqual(77, args.MaxDegreeOfParallelism);

            args = ContentBuilderParams.Parse("build", "--max-degree-of-parallelism", "666");
            Assert.AreEqual(666, args.MaxDegreeOfParallelism);

            args = ContentBuilderParams.Parse("build", "-m", "0");
            Assert.AreEqual(Environment.ProcessorCount, args.MaxDegreeOfParallelism);

            args = ContentBuilderParams.Parse("build", "--max-degree-of-parallelism", "-16");
            Assert.AreEqual(Environment.ProcessorCount, args.MaxDegreeOfParallelism);

            var normalizedParams = new ContentBuilderParams
            {
                MaxDegreeOfParallelism = 0,
            };
            Assert.AreEqual(Environment.ProcessorCount, normalizedParams.MaxDegreeOfParallelism);

            args = ContentBuilderParams.Parse("server");
            Assert.AreEqual(ContentBuilderMode.Server, args.Mode);

            args = ContentBuilderParams.Parse("build", "-p", "WebGL2");
            Assert.AreEqual(TargetPlatform.WebGL2, args.Platform);
        }

        [Test]
        public void ParallelBuild_SharedDependencyContention_BuildsChildOnceAndPropagatesCache()
        {
            using var workspace = new TempWorkspace();
            uint parentCount = 20;
            uint expectedSuccessCount = parentCount * 2;

            workspace.WriteSourceFile("shared.txt", "shared-payload");
            for (var i = 0; i < parentCount; i++)
            {
                workspace.WriteSourceFile($"parent_{i:D2}.txt", $"parent-{i:D2}->shared.txt");
            }

            TextProcessor.Reset();

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<RegexRule>(
                    "^parent_.*\\.txt$",
                    () => new TextImporter(),
                    () => new ParentProcessor("shared.txt", assetName: null));

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 8);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(0u, builder.FailedToBuild);
            Assert.AreEqual(expectedSuccessCount, builder.SucceededToBuild);
            Assert.AreEqual(1, TextProcessor.ProcessCount);

            var childContentInfo = new ContentInfo(
                "Content",
                true,
                new TextImporter(),
                new TextProcessor());

            var expectedChildRelDest = $"Content/shared.{childContentInfo.MakeBuildHash():x}.xnb";
            var expectedChildOutputFile = Path.Combine(workspace.OutputDirectory, expectedChildRelDest).Sanitize();

            Assert.IsTrue(File.Exists(expectedChildOutputFile));

            for (var i = 0; i < parentCount; i++)
            {
                var parentRelDest = $"Content/parent_{i:D2}.xnb";
                var parentCache = builder.ContentCache.ReadContentFileCache(builder, parentRelDest) as ContentFileCache;

                Assert.IsNotNull(parentCache);
                Assert.IsTrue(parentCache!.Dependencies.ContainsKey("shared.txt"), $"Parent {i} missing shared.txt dependency");
                Assert.IsTrue(parentCache.Outputs.ContainsKey(expectedChildRelDest), $"Parent {i} missing shared child output file");
            }
        }

        [Test]
        public void ParallelBuild_SharedDependencyFailure_FailsAllWaitingParentsAndSkipsCleanCache()
        {
            using var workspace = new TempWorkspace();
            uint parentCount = 16;

            workspace.WriteSourceFile("keep_me.txt", "keep-payload");

            var seedBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include("keep_me.txt", new TextImporter(), new TextProcessor());
                return collection;
            });

            Assert.IsTrue(workspace.RunBuilder(seedBuilder, maxDegreeOfParallelism: 1));

            var keepMeOutput = Path.Combine(workspace.OutputDirectory, "Content/keep_me.xnb").Sanitize();

            Assert.IsTrue(File.Exists(keepMeOutput));

            workspace.WriteSourceFile("broken_shared.txt", "broken-payload");
            for (var i = 0; i < parentCount; i++)
            {
                workspace.WriteSourceFile($"fail_parent_{i:D2}.txt", $"fail-{i}");
            }

            FailingProcessor.Reset();

            var failingBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<RegexRule>(
                    "^fail_parent_.*\\.txt$",
                    () => new TextImporter(),
                    () => new FailingParentProcessor("broken_shared.txt"));

                return collection;
            });

            // Use maxDegreeOfParallelism = 4 across 16 parents to verify later batches reuse the current batch failure.
            var succeeded = workspace.RunBuilder(failingBuilder, maxDegreeOfParallelism: 4);

            Assert.IsFalse(succeeded);
            Assert.AreEqual(1, FailingProcessor.AttemptCount);
            Assert.GreaterOrEqual(failingBuilder.FailedToBuild, parentCount);

            // Because FailedToBuild > 0, CleanCache should be skipped so previously built keep_me.xnb remains.
            Assert.IsTrue(File.Exists(keepMeOutput));
        }

        [Test]
        public void ParallelBuild_CopyOnlyAssets_CopiesAllFilesAndRecordsCache()
        {
            using var workspace = new TempWorkspace();
            uint fileCount = 16;

            for (var i = 0; i < fileCount; i++)
            {
                workspace.WriteSourceFile($"raw_{i:D2}.dat", $"raw-test-content-{i:D4}");
            }

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.IncludeCopy<WildcardRule>("*.dat");

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 8);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(0u, builder.FailedToBuild);
            Assert.AreEqual(fileCount, builder.SucceededToBuild);

            for (var i = 0; i < fileCount; i++)
            {
                var copiedFile = Path.Combine(workspace.OutputDirectory, $"Content/raw_{i:D2}.dat").Sanitize();

                Assert.IsTrue(File.Exists(copiedFile));
                Assert.AreEqual($"raw-test-content-{i:D4}", File.ReadAllText(copiedFile));
            }
        }

        [Test]
        public void ParallelBuild_CustomAssetNameWithoutXnbExtension_AppendsXnb()
        {
            using var workspace = new TempWorkspace();
            workspace.WriteSourceFile("child_custom.txt", "custom-child");
            workspace.WriteSourceFile("parent_custom.txt", "custom-parent");

            TextProcessor.Reset();

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include(
                    "parent_custom.txt",
                    new TextImporter(),
                    new ParentProcessor("child_custom.txt", assetName: "sub.xnb.dir/my_custom_child"));

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 4);
            Assert.IsTrue(succeeded);

            var childContentInfo = new ContentInfo(
                "Content",
                true,
                new TextImporter(),
                new TextProcessor());

            var expectedRelDest = $"Content/sub.xnb.dir/my_custom_child.{childContentInfo.MakeBuildHash():x}.xnb";
            var expectedOutputFile = Path.Combine(workspace.OutputDirectory, expectedRelDest).Sanitize();

            Assert.IsTrue(File.Exists(expectedOutputFile), $"Expected compiled custom child at {expectedOutputFile}");
        }

        [Test]
        public void ParallelBuild_BuildAndLoadAsset_WhenCachedOnDisk_ReturnsNonNullObjectAndTracksDependency()
        {
            using var workspace = new TempWorkspace();
            workspace.WriteSourceFile("load_child.txt", "loaded-content-42");
            workspace.WriteSourceFile("load_parent.txt", "parent-content-666");

            // Build load_child.txt first so that a ContentFileCache exists.
            var prebuild = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include("load_child.txt", new TextImporter(), new TextProcessor());
                return collection;
            });

            Assert.IsTrue(workspace.RunBuilder(prebuild, maxDegreeOfParallelism: 1));

            // Then build load_parent.txt which calls BuildAndLoadAsset on: load_child.txt
            var parentBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include("load_child.txt", new TextImporter(), new TextProcessor());
                collection.Include("load_parent.txt", new TextImporter(), new LoadingParentProcessor("load_child.txt"));

                return collection;
            });

            Assert.IsTrue(workspace.RunBuilder(parentBuilder, maxDegreeOfParallelism: 4));
            Assert.AreEqual("PROCESSED: loaded-content-42", LoadingParentProcessor.LastLoadedChildValue);

            var parentCache = parentBuilder
                .ContentCache
                .ReadContentFileCache(parentBuilder, "Content/load_parent.xnb") as ContentFileCache;

            Assert.IsNotNull(parentCache);
            Assert.IsTrue(parentCache.Dependencies.ContainsKey("load_child.txt"));
        }

        [Test]
        public void ParallelBuild_RuleImporterAndProcessorFactories_IsolateStatePerFile()
        {
            using var workspace = new TempWorkspace();
            uint fileCount = 16;

            for (var i = 0; i < fileCount; i++)
            {
                workspace.WriteSourceFile($"stateful_{i:D2}.txt", $"item-{i:D2}");
            }

            StatefulTestImporter.MismatchCount = 0;
            StatefulTestProcessor.MismatchCount = 0;

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>(
                    "stateful_*.txt",
                    () => new StatefulTestImporter
                    {
                        Prefix = "IMPORTER",
                        Tags = [.. StatefulTestImporter.TagsToUse],
                    },
                    () => new StatefulTestProcessor
                    {
                        Suffix = "PROCESSOR",
                        Metadata =
                        {
                            [StatefulTestProcessor.KeyToUse] = StatefulTestProcessor.ValueToUse,
                        }
                    });

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 8);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(0, StatefulTestImporter.MismatchCount);
            Assert.AreEqual(0, StatefulTestProcessor.MismatchCount);
        }

        [Test]
        public void ParallelBuild_DeterministicCacheOutput_MatchesBetweenSerialAndParallel()
        {
            using var serialWorkspace = new TempWorkspace();
            using var parallelWorkspace = new TempWorkspace();

            // Patrick Stewart's birthday: 1940-07-13 around 17:00:00 BST.
            DateTime fixedTimestamp = new(1940, 7, 13, 16, 0, 0, DateTimeKind.Utc);
            for (var i = 0; i < 16; i++)
            {
                var fileA = serialWorkspace.WriteSourceFile($"asset_{i:D2}.txt", $"payload-{i}");
                var fileB = parallelWorkspace.WriteSourceFile($"asset_{i:D2}.txt", $"payload-{i}");

                File.SetLastWriteTimeUtc(fileA, fixedTimestamp);
                File.SetLastWriteTimeUtc(fileB, fixedTimestamp);
            }

            var importerFactory = () => new TextImporter();
            var processorFactory = () => new TextProcessor();

            var serialBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>("asset_*.txt", importerFactory, processorFactory);

                return collection;
            });

            var parallelBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>("asset_*.txt", importerFactory, processorFactory);

                return collection;
            });

            Assert.IsTrue(serialWorkspace.RunBuilder(serialBuilder, maxDegreeOfParallelism: 1));
            Assert.IsTrue(parallelWorkspace.RunBuilder(parallelBuilder, maxDegreeOfParallelism: 8));

            // Verify compiled .xnb output bytes are identical between serial and parallel builds.
            for (var i = 0; i < 12; i++)
            {
                var serialBuiltXnb = Path.Combine(serialWorkspace.OutputDirectory, $"Content/asset_{i:D2}.xnb");
                var parallelBuiltXnb = Path.Combine(parallelWorkspace.OutputDirectory, $"Content/asset_{i:D2}.xnb");

                CollectionAssert.AreEqual(File.ReadAllBytes(serialBuiltXnb), File.ReadAllBytes(parallelBuiltXnb));
            }

            // Sanitize output timestamps to be able to compare cache content ignoring timestamp differences.
            var matchPattern = @"(\.xnb:[ \t]+)[^\r\n]+";
            var replacementPattern = "$1<XNB_TIMESTAMP_PLACEHOLDER>";
            var sanitizedSerialCacheYaml = Regex.Replace(
                File.ReadAllText(Path.Combine(serialWorkspace.IntermediateDirectory, "cache.yaml")),
                matchPattern,
                replacementPattern);

            var sanitizedParallelCacheYaml = Regex.Replace(
                File.ReadAllText(Path.Combine(parallelWorkspace.IntermediateDirectory, "cache.yaml")),
                matchPattern,
                replacementPattern);

            Assert.AreEqual(sanitizedSerialCacheYaml, sanitizedParallelCacheYaml);

            // Verify incremental rebuild loads cache cleanly and skips all 12 up-to-date assets.
            TextProcessor.Reset();
            var incrementalParallelBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>("asset_*.txt",
                    () => new TextImporter(),
                    () => new TextProcessor());

                return collection;
            });

            Assert.IsTrue(parallelWorkspace.RunBuilder(incrementalParallelBuilder, maxDegreeOfParallelism: 8));
            Assert.AreEqual(0, TextProcessor.ProcessCount);
            Assert.AreEqual(16u, incrementalParallelBuilder.SucceededToBuild);
        }

        [Test]
        public void ParallelBuild_SelectiveIncrementalRebuild_OnlyTouchedLeafAndDependentsRebuild()
        {
            using var workspace = new TempWorkspace();
            var leafAPath = workspace.WriteSourceFile("leaf_a.txt", "Leaf A v1");
            workspace.WriteSourceFile("leaf_b.txt", "Leaf B v1");

            for (var i = 0; i < 3; i++)
            {
                workspace.WriteSourceFile($"parent_a_{i:D2}.txt", $"Parent A {i:D2}");
            }

            for (var i = 0; i < 9; i++)
            {
                workspace.WriteSourceFile($"parent_b_{i:D2}.txt", $"Parent B {i:D2}");
            }

            TextProcessor.Reset();
            ParentProcessor.Reset();

            TestContentBuilder CreateBuilder() => new(() =>
            {
                var collection = new ContentCollection();

                collection.Include<WildcardRule>(
                    "parent_a_*.txt",
                    () => new TextImporter(),
                    () => new ParentProcessor("leaf_a.txt", assetName: null));

                collection.Include<WildcardRule>(
                    "parent_b_*.txt",
                    () => new TextImporter(),
                    () => new ParentProcessor("leaf_b.txt", assetName: null));

                return collection;
            });

            var initialBuilder = CreateBuilder();

            Assert.IsTrue(workspace.RunBuilder(initialBuilder, maxDegreeOfParallelism: 8));
            Assert.AreEqual(2, TextProcessor.ProcessCount);
            Assert.AreEqual(12, ParentProcessor.ProcessCount);

            // Touch leaf_a.txt with a newer timestamp and rebuild in parallel
            TextProcessor.Reset();
            ParentProcessor.Reset();

            File.WriteAllText(leafAPath, "Leaf A v2");
            File.SetLastWriteTimeUtc(leafAPath, DateTime.UtcNow.AddSeconds(5));

            var incrementalBuilder = CreateBuilder();

            Assert.IsTrue(workspace.RunBuilder(incrementalBuilder, maxDegreeOfParallelism: 8));
            Assert.AreEqual(1, TextProcessor.ProcessCount);
            Assert.AreEqual(3, ParentProcessor.ProcessCount);
        }

        [Test]
        public void ParallelBuild_ContentBuilderLogger_IsolatesAsyncLocalFileStacksAcrossThreads()
        {
            var rootDir = Directory.GetCurrentDirectory();
            var logger = new MonoGame.Framework.Content.Pipeline.Builder.Logger.ContentBuilderLogger
            {
                LoggerRootDirectory = rootDir,
            };

            var errorCount = 0;
            var tasks = new Task[50];
            for (var i = 0; i < tasks.Length; i++)
            {
                var id = i;
                tasks[i] = Task.Run(async () =>
                {
                    try
                    {
                        var parentFile = $"parent_{id:D2}.txt";
                        var childFile = $"child_{id:D2}.txt";

                        logger.PushFile(Path.Combine(rootDir, parentFile));
                        logger.Indent();

                        await Task.Delay(5);

                        if (logger.GetCurrentFilename() != parentFile)
                        {
                            Interlocked.Increment(ref errorCount);
                        }

                        logger.PushFile(Path.Combine(rootDir, childFile));
                        logger.Indent();

                        await Task.Delay(5);

                        if (logger.GetCurrentFilename() != childFile)
                        {
                            Interlocked.Increment(ref errorCount);
                        }

                        logger.Unindent();
                        logger.PopFile();

                        if (logger.GetCurrentFilename() != parentFile)
                        {
                            Interlocked.Increment(ref errorCount);
                        }

                        logger.Unindent();
                        logger.PopFile();

                        if (!string.IsNullOrEmpty(logger.GetCurrentFilename()))
                        {
                            Interlocked.Increment(ref errorCount);
                        }
                    }
                    catch
                    {
                        Interlocked.Increment(ref errorCount);
                    }
                });
            }

            Task.WaitAll(tasks);

            Assert.AreEqual(0, errorCount);
        }

        [Test]
        public void ParallelBuild_SameOutputFromDifferentSources_FailsWithOutputConflict()
        {
            using var workspace = new TempWorkspace();

            // Test for collision in top-level assets.
            workspace.WriteSourceFile("dir_a/collide.txt", "source-a");
            workspace.WriteSourceFile("dir_b/collide.txt", "source-b");

            StatefulTestProcessor.ResetCount();
            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();

                collection.Include(
                    "dir_a/collide.txt",
                    "collide",
                    new TextImporter(),
                    new StatefulTestProcessor
                    {
                        Suffix = "A",
                        Metadata =
                        {
                            [StatefulTestProcessor.KeyToUse] = StatefulTestProcessor.ValueToUse,
                        }
                    });

                collection.Include(
                    "dir_b/collide.txt",
                    "collide",
                    new TextImporter(),
                    new StatefulTestProcessor
                    {
                        Suffix = "B",
                        Metadata =
                        {
                            [StatefulTestProcessor.KeyToUse] = StatefulTestProcessor.ValueToUse,
                        }
                    });

                return collection;
            });

            var topLevelCollisionTestResult = workspace.RunBuilder(builder, maxDegreeOfParallelism: 4);

            Assert.IsFalse(topLevelCollisionTestResult);
            Assert.AreEqual(1u, builder.FailedToBuild);
            Assert.AreEqual(1u, builder.SucceededToBuild);

            // Test for collision in children.
            workspace.WriteSourceFile("parent_1.txt", "Parent 1");
            workspace.WriteSourceFile("parent_2.txt", "Parent 2");

            for (var i = 0; i < 20; i++)
            {
                var childCollisionBuilder = new TestContentBuilder(() =>
                {
                    var collection = new ContentCollection();

                    collection.Include(
                        "parent_1.txt",
                        new TextImporter(),
                        new ParentProcessor("dir_a/collide.txt", assetName: "shared_custom_child"));

                    collection.Include(
                        "parent_2.txt",
                        new TextImporter(),
                        new ParentProcessor("dir_b/collide.txt", assetName: "shared_custom_child"));

                    return collection;
                });

                var childCollisionTestResult = workspace.RunBuilder(childCollisionBuilder, maxDegreeOfParallelism: 4, rebuild: true);

                Assert.IsFalse(childCollisionTestResult);
                Assert.AreEqual(2u, childCollisionBuilder.FailedToBuild);
                Assert.AreEqual(2u, childCollisionBuilder.SucceededToBuild);
            }
        }

        [Test]
        public void ParallelBuild_SharedDependencyCaseInsensitivePath_BuildsChildOnceOnCaseInsensitiveOS()
        {
            if (!OperatingSystem.IsWindows() && !OperatingSystem.IsMacOS())
            {
                Assert.Ignore("Case-insensitive file paths only apply to Windows and macOS.");
            }

            using var workspace = new TempWorkspace();
            workspace.WriteSourceFile("SharedDependency.txt", "case-payload");
            workspace.WriteSourceFile("parent_upper.txt", "upper");
            workspace.WriteSourceFile("parent_lower.txt", "lower");

            TextProcessor.Reset();

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();

                collection.Include(
                    "parent_upper.txt",
                    new TextImporter(),
                    new ParentProcessor("SharedDependency.txt", assetName: null));

                collection.Include(
                    "parent_lower.txt",
                    new TextImporter(),
                    new ParentProcessor("shareddependency.txt", assetName: null));

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 4);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(0u, builder.FailedToBuild);
            Assert.AreEqual(1, TextProcessor.ProcessCount);
        }

        [Test]
        public void ConcurrencyLimit_SharedChildAcrossParents_SameLimitedType_DoesNotHang()
        {
            ConcurrencyProbe.Reset();
            using var topLevelEntered = new ManualResetEventSlim(false);
            using var childImportedByScene = new ManualResetEventSlim(false);
            SharedChildPrefabProcessor.TopLevelEnteredSignal = topLevelEntered;
            SharedChildPrefabProcessor.ProceedToBuildChildSignal = childImportedByScene;
            SignalingTextImporter.ImportedSignal = childImportedByScene;

            try
            {
                using var workspace = new TempWorkspace();
                workspace.WriteSourceFile("parent_prefab.txt", "prefab-root");
                workspace.WriteSourceFile("parent_scene.txt", "scene-root");
                workspace.WriteSourceFile("shared_sub.txt", "shared-child-payload");

                var builder = new TestContentBuilder(() =>
                {
                    var collection = new ContentCollection();
                    collection.Include(
                        "parent_prefab.txt",
                        new TextImporter(),
                        new SharedChildPrefabProcessor { ChildRelativePath = "shared_sub.txt" });
                    collection.Include(
                        "parent_scene.txt",
                        new TextImporter(),
                        new SharedChildSceneProcessor { ChildRelativePath = "shared_sub.txt" });

                    return collection;
                });

                var buildTask = Task.Run(() => workspace.RunBuilder(builder, maxDegreeOfParallelism: 4));
                var completedInTime = buildTask.Wait(TimeSpan.FromSeconds(4));

                Assert.IsTrue(completedInTime, "Shared child build across parents with same limited processor type deadlocked!");
                Assert.IsTrue(buildTask.Result);
                Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(SharedChildPrefabProcessor)));
            }
            finally
            {
                SharedChildPrefabProcessor.TopLevelEnteredSignal = null;
                SharedChildPrefabProcessor.ProceedToBuildChildSignal = null;
                SignalingTextImporter.ImportedSignal = null;
            }
        }

        [Test]
        public void ConcurrencyLimit_CrossTypeNesting_AtoB_BtoA_DoesNotHang()
        {
            ConcurrencyProbe.Reset();
            using (var enteredA = new ManualResetEventSlim(false))
            using (var enteredB = new ManualResetEventSlim(false))
            {
                CrossCycleProcessorA.EnteredASignal = enteredA;
                CrossCycleProcessorA.EnteredBSignal = enteredB;

                try
                {
                    using var convertWorkspace = new TempWorkspace();
                    convertWorkspace.WriteSourceFile("conv_a.txt", "from-a");
                    convertWorkspace.WriteSourceFile("conv_b.txt", "from-b");

                    var convertBuilder = new TestContentBuilder(() =>
                    {
                        var collection = new ContentCollection();
                        collection.Include(
                            "conv_a.txt",
                            new TextImporter(),
                            new CrossCycleProcessorA { UseConvert = true });
                        collection.Include(
                            "conv_b.txt",
                            new TextImporter(),
                            new CrossCycleProcessorB { UseConvert = true });

                        return collection;
                    });

                    var convertTask = Task.Run(() => convertWorkspace.RunBuilder(convertBuilder, maxDegreeOfParallelism: 4));
                    Assert.IsTrue(convertTask.Wait(TimeSpan.FromSeconds(5)), "Cross-type Convert cycle deadlocked!");
                    Assert.IsTrue(convertTask.Result);
                    Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(CrossCycleProcessorA)));
                    Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(CrossCycleProcessorB)));
                }
                finally
                {
                    CrossCycleProcessorA.EnteredASignal = null;
                    CrossCycleProcessorA.EnteredBSignal = null;
                }
            }

            ConcurrencyProbe.Reset();
            using (var enteredA = new ManualResetEventSlim(false))
            using (var enteredB = new ManualResetEventSlim(false))
            {
                CrossCycleProcessorA.EnteredASignal = enteredA;
                CrossCycleProcessorA.EnteredBSignal = enteredB;

                try
                {
                    using var assetWorkspace = new TempWorkspace();
                    assetWorkspace.WriteSourceFile("top_a.txt", "root-a");
                    assetWorkspace.WriteSourceFile("top_b.txt", "root-b");
                    assetWorkspace.WriteSourceFile("leaf_a.txt", "leaf-a");
                    assetWorkspace.WriteSourceFile("leaf_b.txt", "leaf-b");

                    var assetBuilder = new TestContentBuilder(() =>
                    {
                        var collection = new ContentCollection();
                        collection.Include(
                            "top_a.txt",
                            new TextImporter(),
                            new CrossCycleProcessorA { ChildRelativePath = "leaf_b.txt" });
                        collection.Include(
                            "top_b.txt",
                            new TextImporter(),
                            new CrossCycleProcessorB { ChildRelativePath = "leaf_a.txt" });

                        return collection;
                    });

                    var assetTask = Task.Run(() => assetWorkspace.RunBuilder(assetBuilder, maxDegreeOfParallelism: 4));
                    Assert.IsTrue(assetTask.Wait(TimeSpan.FromSeconds(5)), "Cross-type BuildAsset cycle deadlocked!");
                    Assert.IsTrue(assetTask.Result);
                    Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(CrossCycleProcessorA)));
                    Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(CrossCycleProcessorB)));
                }
                finally
                {
                    CrossCycleProcessorA.EnteredASignal = null;
                    CrossCycleProcessorA.EnteredBSignal = null;
                }
            }
        }

        [Test]
        public void ConcurrencyLimit_ThreeThreadCycle_AdmitsOnlyOneBorrower()
        {
            ConcurrencyProbe.Reset();
            ThreeThreadPoolBProcessor.EnteredBCount = 0;
            using var holdA = new ManualResetEventSlim(false);
            using var bothEnteredB = new ManualResetEventSlim(false);
            using var childBClaimed = new ManualResetEventSlim(false);
            ThreeThreadPoolAProcessor.HoldASignal = holdA;
            ThreeThreadPoolAProcessor.BothBWaitingOnASignal = childBClaimed;
            ThreeThreadPoolBProcessor.BothEnteredBSignal = bothEnteredB;
            SignalingTextImporter.ImportedSignal = childBClaimed;

            try
            {
                using var workspace = new TempWorkspace();
                workspace.WriteSourceFile("item_a.txt", "a");
                workspace.WriteSourceFile("item_b1.txt", "b1");
                workspace.WriteSourceFile("item_b2.txt", "b2");
                workspace.WriteSourceFile("item_scene.txt", "scene");
                workspace.WriteSourceFile("shared_b.txt", "shared-b");

                var builder = new TestContentBuilder(() =>
                {
                    var collection = new ContentCollection();
                    collection.Include(
                        "item_a.txt",
                        new TextImporter(),
                        new ThreeThreadPoolAProcessor { ChildRelativePath = "shared_b.txt" });
                    collection.Include(
                        "item_b1.txt",
                        new TextImporter(),
                        new ThreeThreadPoolBProcessor { ConvertToA = true });
                    collection.Include(
                        "item_b2.txt",
                        new TextImporter(),
                        new ThreeThreadPoolBProcessor { ConvertToA = true });
                    collection.Include(
                        "item_scene.txt",
                        new TextImporter(),
                        new SharedChildSceneProcessorToPoolB { ChildRelativePath = "shared_b.txt" });

                    return collection;
                });

                var buildTask = Task.Run(() => workspace.RunBuilder(builder, maxDegreeOfParallelism: 8));
                Assert.IsTrue(buildTask.Wait(TimeSpan.FromSeconds(6)), "Three-thread cycle deadlocked!");
                Assert.IsTrue(buildTask.Result);
                Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(ThreeThreadPoolAProcessor)));
                Assert.LessOrEqual(ConcurrencyProbe.GetPeak(typeof(ThreeThreadPoolBProcessor)), 2);
            }
            finally
            {
                ThreeThreadPoolAProcessor.HoldASignal = null;
                ThreeThreadPoolAProcessor.BothBWaitingOnASignal = null;
                ThreeThreadPoolBProcessor.BothEnteredBSignal = null;
                SignalingTextImporter.ImportedSignal = null;
            }
        }

        [Test]
        public void ConcurrencyLimit_Default_SerializesCustomImporterAndProcessor()
        {
            ConcurrencyProbe.Reset();
            using var workspace = new TempWorkspace();

            for (var i = 0; i < 8; i++)
            {
                workspace.WriteSourceFile($"default_{i}.txt", $"payload-{i}");
            }

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>(
                    "default_*.txt",
                    () => new DefaultLimitedImporter(),
                    () => new DefaultLimitedProcessor());

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 8);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(DefaultLimitedImporter)));
            Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(DefaultLimitedProcessor)));
        }

        [Test]
        public void ConcurrencyLimit_BuiltInImportersAndProcessors_DefaultToZero_WhileSubclassesDefaultToOne()
        {
            var pipelineAssembly = typeof(IContentImporter).Assembly;
            var builtInJobTypes = new List<Type>();
            foreach (var type in pipelineAssembly.GetExportedTypes())
            {
                if (!type.IsAbstract && typeof(IConcurrentJob).IsAssignableFrom(type))
                {
                    builtInJobTypes.Add(type);
                }
            }

            Assert.AreEqual(25, builtInJobTypes.Count);
            foreach (var type in builtInJobTypes)
            {
                var instance = (IConcurrentJob)Activator.CreateInstance(type);
                Assert.AreEqual(0, instance.ConcurrencyLimit, $"Built-in type {type.Name} should default to ConcurrencyLimit = 0.");
            }

            Assert.AreEqual(1, new UnoptedXmlImporterSubclass().ConcurrencyLimit);
            Assert.AreEqual(1, new UnoptedOpenAssetImporterSubclass().ConcurrencyLimit);
            Assert.AreEqual(1, new UnoptedModelProcessorSubclass().ConcurrencyLimit);
            Assert.AreEqual(1, new UnoptedPassThroughProcessorSubclass().ConcurrencyLimit);

            Assert.AreEqual(0, new NormalMappingModelProcessor().ConcurrencyLimit);
            Assert.AreEqual(2, new PropertyOptInPassThroughProcessorSubclass().ConcurrencyLimit);
            Assert.AreEqual(0, new CtorOptInPassThroughProcessorSubclass().ConcurrencyLimit);
            Assert.AreEqual(4, new UnoptedPassThroughProcessorSubclass { ConcurrencyLimit = 4 }.ConcurrencyLimit);
            Assert.AreEqual(2, (new PassThroughProcessor { ConcurrencyLimit = 2 }).ConcurrencyLimit);
        }

        [Test]
        public void ConcurrencyLimit_NonOptedBuiltInImporterAndProcessorSubclasses_SerializeInParallelBuild()
        {
            ConcurrencyProbe.Reset();
            using var workspace = new TempWorkspace();

            for (var i = 0; i < 8; i++)
            {
                workspace.WriteSourceFile(
                    $"sub_default_{i}.xml",
                    $"<XnaContent><Asset Type=\"System.String\">payload-{i}</Asset></XnaContent>");
            }

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>(
                    "sub_default_*.xml",
                    () => new UnoptedXmlImporterSubclass(),
                    () => new UnoptedPassThroughProcessorSubclass());

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 8);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(UnoptedXmlImporterSubclass)));
            Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(UnoptedPassThroughProcessorSubclass)));
        }

        [Test]
        public void ConcurrencyLimit_InstanceOverride_CapsAtConfiguredValue()
        {
            ConcurrencyProbe.Reset();
            using var workspace = new TempWorkspace();

            for (var i = 0; i < 8; i++)
            {
                workspace.WriteSourceFile($"cap2_{i}.txt", $"payload-{i}");
            }

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>(
                    "cap2_*.txt",
                    () => new TextImporter(),
                    () => new DefaultLimitedProcessor { ConcurrencyLimit = 2, SleepMs = 50 });

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 8);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(2, ConcurrencyProbe.GetPeak(typeof(DefaultLimitedProcessor)));
        }

        [Test]
        public void ConcurrencyLimit_MixedInstanceLimits_ShareOneTypePool()
        {
            for (var order = 0; order < 2; order++)
            {
                ConcurrencyProbe.Reset();
                using var workspace = new TempWorkspace();

                for (var i = 0; i < 6; i++)
                {
                    workspace.WriteSourceFile($"group_a_{i}.txt", $"a-{i}");
                    workspace.WriteSourceFile($"group_b_{i}.txt", $"b-{i}");
                }

                var limitOneFirst = order == 0;
                var builder = new TestContentBuilder(() =>
                {
                    var collection = new ContentCollection();
                    if (limitOneFirst)
                    {
                        collection.Include<WildcardRule>(
                            "group_a_*.txt",
                            () => new TextImporter(),
                            () => new DefaultLimitedProcessor { ConcurrencyLimit = 1, SleepMs = 30 });
                        collection.Include<WildcardRule>(
                            "group_b_*.txt",
                            () => new TextImporter(),
                            () => new DefaultLimitedProcessor { ConcurrencyLimit = 3, SleepMs = 40 });
                    }
                    else
                    {
                        collection.Include<WildcardRule>(
                            "group_a_*.txt",
                            () => new TextImporter(),
                            () => new DefaultLimitedProcessor { ConcurrencyLimit = 3, SleepMs = 40 });
                        collection.Include<WildcardRule>(
                            "group_b_*.txt",
                            () => new TextImporter(),
                            () => new DefaultLimitedProcessor { ConcurrencyLimit = 1, SleepMs = 30 });
                    }

                    return collection;
                });

                var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 8);

                Assert.IsTrue(succeeded);
                Assert.LessOrEqual(ConcurrencyProbe.GetPeak(typeof(DefaultLimitedProcessor)), 3);
                Assert.AreEqual(0, ConcurrencyProbe.GetOverlapWithLimitOneCount(typeof(DefaultLimitedProcessor)));
            }
        }

        [Test]
        public void ConcurrencyLimit_GetterOnlyOverride_IgnoresConsumerSetter()
        {
            ConcurrencyProbe.Reset();
            using var workspace = new TempWorkspace();

            for (var i = 0; i < 6; i++)
            {
                workspace.WriteSourceFile($"locked_{i}.txt", $"item-{i}");
            }

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>(
                    "locked_*.txt",
                    () => new TextImporter(),
                    () => new GetterOnlyLockedProcessor { ConcurrencyLimit = 8 });

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 8);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(GetterOnlyLockedProcessor)));
        }

        [Test]
        public void ConcurrencyLimit_FanOutInsideLimitedProcessor_DoesNotHang()
        {
            ConcurrencyProbe.Reset();
            using var parentExited = new ManualResetEventSlim(false);
            using var siblingHolding = new ManualResetEventSlim(false);
            FanOutLimitedProcessor.ParentExitedSignal = parentExited;
            FanOutLimitedProcessor.SiblingHoldingSignal = siblingHolding;
            FanOutLimitedProcessor.FireAndForgetTask = null;

            try
            {
                using var workspace = new TempWorkspace();
                workspace.WriteSourceFile("fanout.txt", "fan");
                workspace.WriteSourceFile("fire_and_forget.txt", "faf");
                workspace.WriteSourceFile("sibling_holder.txt", "sib");

                var builder = new TestContentBuilder(() =>
                {
                    var collection = new ContentCollection();
                    collection.Include(
                        "fanout.txt",
                        new TextImporter(),
                        new FanOutLimitedProcessor { Mode = 1 });
                    collection.Include(
                        "fire_and_forget.txt",
                        new TextImporter(),
                        new FanOutLimitedProcessor { Mode = 2 });

                    return collection;
                });

                var buildTask = Task.Run(() => workspace.RunBuilder(builder, maxDegreeOfParallelism: 4));
                Assert.IsTrue(buildTask.Wait(TimeSpan.FromSeconds(5)), "Fan-out inside limited processor deadlocked!");
                Assert.IsTrue(buildTask.Result);

                ConcurrencyProbe.Reset();
                var siblingTask = Task.Run(() => builder.BuildAndWriteContent(
                    "sibling_holder.txt",
                    new ContentInfo("Content", true, new TextImporter(), new FanOutLimitedProcessor { Mode = 3 })));
                Assert.IsTrue(siblingHolding.Wait(TimeSpan.FromSeconds(3)), "Sibling FanOutLimitedProcessor did not acquire slot!");
                parentExited.Set();
                Assert.IsNotNull(FanOutLimitedProcessor.FireAndForgetTask);
                Assert.IsTrue(FanOutLimitedProcessor.FireAndForgetTask.Wait(TimeSpan.FromSeconds(5)));
                Assert.IsTrue(siblingTask.Wait(TimeSpan.FromSeconds(5)));
                Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(FanOutLimitedProcessor)));
            }
            finally
            {
                FanOutLimitedProcessor.ParentExitedSignal = null;
                FanOutLimitedProcessor.SiblingHoldingSignal = null;
                FanOutLimitedProcessor.FireAndForgetTask = null;
            }
        }

        [Test]
        public void ConcurrencyLimit_IndependentJobs_NeverOverlap_WhileHolderIsNested()
        {
            ConcurrencyProbe.Reset();
            UncontendedNestingPrefabProcessor.OverlapDetectedCount = 0;
            using var workspace = new TempWorkspace();
            workspace.WriteSourceFile("prefab_parent.txt", "p1");
            workspace.WriteSourceFile("prefab_other_1.txt", "p2");
            workspace.WriteSourceFile("prefab_other_2.txt", "p3");
            workspace.WriteSourceFile("uncontended_child.txt", "child");

            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include(
                    "prefab_parent.txt",
                    new TextImporter(),
                    new UncontendedNestingPrefabProcessor { ChildRelativePath = "uncontended_child.txt" });
                collection.Include(
                    "prefab_other_1.txt",
                    new TextImporter(),
                    new UncontendedNestingPrefabProcessor());
                collection.Include(
                    "prefab_other_2.txt",
                    new TextImporter(),
                    new UncontendedNestingPrefabProcessor());

                return collection;
            });

            var succeeded = workspace.RunBuilder(builder, maxDegreeOfParallelism: 4);

            Assert.IsTrue(succeeded);
            Assert.AreEqual(0, UncontendedNestingPrefabProcessor.OverlapDetectedCount);
        }

        [Test]
        public void ConcurrencyLimit_ChangingLimit_DoesNotInvalidateCacheOrHash()
        {
            var info1 = new ContentInfo(
                "Content",
                true,
                new DefaultLimitedImporter { ConcurrencyLimit = 1 },
                new DefaultLimitedProcessor { ConcurrencyLimit = 1 });
            var info2 = new ContentInfo(
                "Content",
                true,
                new DefaultLimitedImporter { ConcurrencyLimit = 8 },
                new DefaultLimitedProcessor { ConcurrencyLimit = 8 });

            Assert.AreEqual(info1.MakeBuildHash(), info2.MakeBuildHash());

            var hash = new MonoGame.Framework.Utilities.Hash();
            ContentBuilderHelper.HashTypeAndProperties(new TextProcessor { ConcurrencyLimit = 4 }, ref hash);
            var hash2 = new MonoGame.Framework.Utilities.Hash();
            ContentBuilderHelper.HashTypeAndProperties(new TextProcessor { ConcurrencyLimit = 0 }, ref hash2);

            Assert.AreEqual(hash.Value, hash2.Value);

            using var workspace = new TempWorkspace();
            workspace.WriteSourceFile("cached_limit.txt", "cache-payload");

            TextProcessor.Reset();
            var firstBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include(
                    "cached_limit.txt",
                    new TextImporter { ConcurrencyLimit = 1 },
                    new TextProcessor { ConcurrencyLimit = 1 });

                return collection;
            });

            Assert.IsTrue(workspace.RunBuilder(firstBuilder, maxDegreeOfParallelism: 2));
            Assert.AreEqual(1, TextProcessor.ProcessCount);

            var secondBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include(
                    "cached_limit.txt",
                    new TextImporter { ConcurrencyLimit = 8 },
                    new TextProcessor { ConcurrencyLimit = 8 });

                return collection;
            });

            Assert.IsTrue(workspace.RunBuilder(secondBuilder, maxDegreeOfParallelism: 2));
            Assert.AreEqual(1, TextProcessor.ProcessCount, "Changing ConcurrencyLimit should hit the cache without rebuilding.");
        }

        [Test]
        public void ConcurrencyLimit_LimitTwoPool_OneHolderRunning_NoBorrow()
        {
            ConcurrencyProbe.Reset();
            using var holder1BlockedOnPath = new ManualResetEventSlim(false);
            SignalingTextImporter.ImportedSignal = holder1BlockedOnPath;

            try
            {
                using var workspace = new TempWorkspace();
                workspace.WriteSourceFile("limit2_parent.txt", "p1");
                workspace.WriteSourceFile("limit2_running.txt", "p2");
                workspace.WriteSourceFile("limit2_scene.txt", "scene");
                workspace.WriteSourceFile("limit2_shared.txt", "shared");

                var builder = new TestContentBuilder(() =>
                {
                    var collection = new ContentCollection();
                    collection.Include(
                        "limit2_parent.txt",
                        new TextImporter(),
                        new LimitTwoPoolProcessor { ChildRelativePath = "limit2_shared.txt" });
                    collection.Include(
                        "limit2_running.txt",
                        new TextImporter(),
                        new LimitTwoPoolProcessor { RunningSleepMs = 120 });
                    collection.Include(
                        "limit2_scene.txt",
                        new TextImporter(),
                        new LimitTwoSceneProcessor { ChildRelativePath = "limit2_shared.txt" });

                    return collection;
                });

                var buildTask = Task.Run(() => workspace.RunBuilder(builder, maxDegreeOfParallelism: 4));

                Assert.IsTrue(buildTask.Wait(TimeSpan.FromSeconds(5)), "Limit-2 pool with one running holder hung!");
                Assert.IsTrue(buildTask.Result);
                Assert.LessOrEqual(ConcurrencyProbe.GetPeak(typeof(LimitTwoPoolProcessor)), 2);
                Assert.LessOrEqual(LimitTwoPoolProcessor.PeakAllocatedInstances, 2);
            }
            finally
            {
                SignalingTextImporter.ImportedSignal = null;
            }
        }

        [Test]
        public void ConcurrencyLimit_LimitTwoIntermediatePool_WithActiveLeaf_NeverViolatesLimitOne()
        {
            ConcurrencyProbe.Reset();
            ScriptedImporter.OnImport.Clear();
            ScriptedProcessor.Scripts.Clear();

            using var slowLeafClaimed = new ManualResetEventSlim(false);
            using var sharedXClaimed = new ManualResetEventSlim(false);
            using var t3InB = new ManualResetEventSlim(false);
            using var t4ApproachingLeaf = new ManualResetEventSlim(false);
            using var t1ApproachingSharedX = new ManualResetEventSlim(false);
            using var t3ApproachingPoolA = new ManualResetEventSlim(false);

            try
            {
                ScriptedImporter.OnImport["leaf_imp"] = _ => slowLeafClaimed.Set();
                ScriptedImporter.OnImport["shared_x_imp"] = _ => sharedXClaimed.Set();

                ScriptedProcessor.Scripts["leaf_proc"] = (input, _) =>
                {
                    t3ApproachingPoolA.Wait(TimeSpan.FromSeconds(4));

                    Thread.Sleep(35);

                    return $"LEAF:{input.Text}";
                };

                ScriptedProcessor.Scripts["leaf_starter"] = (input, context) =>
                {
                    var fullLeafPath = Path.Combine(context.ProjectDirectory, "slow_leaf.txt");
                    var extRef = new ExternalReference<TextContent>(fullLeafPath, input.ContentIdentity);
                    var built = context.BuildAsset<TextContent, string>(
                        extRef,
                        new ScriptedImporter { Script = "leaf_imp" },
                        new ScriptedProcessor { ConcurrencyLimit = 0, Script = "leaf_proc" },
                        assetName: "slow_leaf_out");

                    return $"STARTER:{built.Filename}";
                };

                ScriptedProcessor.Scripts["t4_b"] = (input, context) =>
                    ConcurrencyProbe.Execute(typeof(ScriptedPoolBProcessor), () =>
                    {
                        slowLeafClaimed.Wait(TimeSpan.FromSeconds(4));

                        t4ApproachingLeaf.Set();
                        var fullLeafPath = Path.Combine(context.ProjectDirectory, "slow_leaf.txt");
                        var extRef = new ExternalReference<TextContent>(fullLeafPath, input.ContentIdentity);
                        var built = ConcurrencyProbe.PauseDuring(
                            typeof(ScriptedPoolBProcessor),
                            () => context.BuildAsset<TextContent, string>(
                                extRef,
                                new ScriptedImporter { Script = "leaf_imp" },
                                new ScriptedProcessor { ConcurrencyLimit = 0, Script = "leaf_proc" },
                                assetName: "slow_leaf_out"));

                        return $"T4:{built.Filename}";
                    });

                ScriptedProcessor.Scripts["shared_x_b"] = (input, _) =>
                    ConcurrencyProbe.Execute(typeof(ScriptedPoolBProcessor), () =>
                    {
                        Thread.Sleep(10);

                        return $"SHARED_X:{input.Text}";
                    });

                ScriptedProcessor.Scripts["t2_scene"] = (input, context) =>
                {
                    t3InB.Wait(TimeSpan.FromSeconds(4));

                    t4ApproachingLeaf.Wait(TimeSpan.FromSeconds(4));

                    Thread.Sleep(15);

                    var fullSharedPath = Path.Combine(context.ProjectDirectory, "shared_x.txt");
                    var extRef = new ExternalReference<TextContent>(fullSharedPath, input.ContentIdentity);
                    var built = context.BuildAsset<TextContent, string>(
                        extRef,
                        new ScriptedImporter { Script = "shared_x_imp" },
                        new ScriptedPoolBProcessor { Script = "shared_x_b" },
                        assetName: "shared_x_out");

                    return $"T2:{built.Filename}";
                };

                ScriptedProcessor.Scripts["t1_a"] = (input, context) =>
                    ConcurrencyProbe.Execute(typeof(ScriptedPoolAProcessor), () =>
                    {
                        sharedXClaimed.Wait(TimeSpan.FromSeconds(4));

                        Thread.Sleep(15);

                        t1ApproachingSharedX.Set();
                        var fullSharedPath = Path.Combine(context.ProjectDirectory, "shared_x.txt");
                        var extRef = new ExternalReference<TextContent>(fullSharedPath, input.ContentIdentity);
                        var built = ConcurrencyProbe.PauseDuring(
                            typeof(ScriptedPoolAProcessor),
                            () => context.BuildAsset<TextContent, string>(
                                extRef,
                                new ScriptedImporter { Script = "shared_x_imp" },
                                new ScriptedPoolBProcessor { Script = "shared_x_b" },
                                assetName: "shared_x_out"));

                        Thread.Sleep(60);

                        return $"T1:{built.Filename}";
                    });

                ScriptedProcessor.Scripts["t3_a_inner"] = (input, _) =>
                    ConcurrencyProbe.Execute(typeof(ScriptedPoolAProcessor), () =>
                    {
                        Thread.Sleep(140);

                        return $"T3_A:{input.Text}";
                    });

                ScriptedProcessor.Scripts["t3_b"] = (input, context) =>
                    ConcurrencyProbe.Execute(typeof(ScriptedPoolBProcessor), () =>
                    {
                        t3InB.Set();

                        t1ApproachingSharedX.Wait(TimeSpan.FromSeconds(4));

                        Thread.Sleep(20);

                        t3ApproachingPoolA.Set();
                        var converted = ConcurrencyProbe.PauseDuring(
                            typeof(ScriptedPoolBProcessor),
                            () => context.Convert<TextContent, string>(
                                input,
                                new ScriptedPoolAProcessor { Script = "t3_a_inner" }));

                        return $"T3:{converted}";
                    });

                using var workspace = new TempWorkspace();
                workspace.WriteSourceFile("leaf_starter.txt", "starter");
                workspace.WriteSourceFile("b_holder_1.txt", "b1");
                workspace.WriteSourceFile("b_holder_2.txt", "b2");
                workspace.WriteSourceFile("scene_x.txt", "scene");
                workspace.WriteSourceFile("a_holder.txt", "a1");
                workspace.WriteSourceFile("slow_leaf.txt", "leaf");
                workspace.WriteSourceFile("shared_x.txt", "shared");

                var builder = new TestContentBuilder(() =>
                {
                    var collection = new ContentCollection();
                    collection.Include(
                        "leaf_starter.txt",
                        new TextImporter(),
                        new ScriptedProcessor { ConcurrencyLimit = 0, Script = "leaf_starter" });
                    collection.Include(
                        "b_holder_1.txt",
                        new TextImporter(),
                        new ScriptedPoolBProcessor { Script = "t3_b" });
                    collection.Include(
                        "b_holder_2.txt",
                        new TextImporter(),
                        new ScriptedPoolBProcessor { Script = "t4_b" });
                    collection.Include(
                        "scene_x.txt",
                        new TextImporter(),
                        new ScriptedProcessor { ConcurrencyLimit = 0, Script = "t2_scene" });
                    collection.Include(
                        "a_holder.txt",
                        new TextImporter(),
                        new ScriptedPoolAProcessor { Script = "t1_a" });

                    return collection;
                });

                var buildTask = Task.Run(() => workspace.RunBuilder(builder, maxDegreeOfParallelism: 8));

                Assert.IsTrue(buildTask.Wait(TimeSpan.FromSeconds(6)), "Multi-slot intermediate pool with active leaf hung!");
                Assert.IsTrue(buildTask.Result);
                Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(ScriptedPoolAProcessor)));
            }
            finally
            {
                ScriptedImporter.OnImport.Clear();
                ScriptedProcessor.Scripts.Clear();
            }
        }

        [Test]
        public void ConcurrencyLimit_UnlimitedParentFanOut_IntoLimitedChild_DoesNotHang()
        {
            ConcurrencyProbe.Reset();
            ScriptedImporter.OnImport.Clear();
            ScriptedProcessor.Scripts.Clear();

            using var holderEnteredPoolA = new ManualResetEventSlim(false);
            using var levelClaimedByT2 = new ManualResetEventSlim(false);
            using var workerStarted = new ManualResetEventSlim(false);

            try
            {
                ScriptedImporter.OnImport["level_imp"] = _ => levelClaimedByT2.Set();

                ScriptedProcessor.Scripts["a_leaf"] = (input, _) =>
                    ConcurrencyProbe.Execute(typeof(ScriptedPoolAProcessor), () =>
                    {
                        Thread.Sleep(25);

                        return $"A_LEAF:{input.Text}";
                    });

                ScriptedProcessor.Scripts["level_fanout"] = (input, context) =>
                {
                    var worker = Task.Run(() =>
                    {
                        workerStarted.Set();
                        return context.Convert<TextContent, string>(
                            input,
                            new ScriptedPoolAProcessor { Script = "a_leaf" });
                    });

                    workerStarted.Wait(TimeSpan.FromSeconds(4));

                    return worker.GetAwaiter().GetResult();
                };

                ScriptedProcessor.Scripts["holder_a"] = (input, context) =>
                    ConcurrencyProbe.Execute(typeof(ScriptedPoolAProcessor), () =>
                    {
                        holderEnteredPoolA.Set();

                        levelClaimedByT2.Wait(TimeSpan.FromSeconds(4));

                        var fullLevelPath = Path.Combine(context.ProjectDirectory, "level.txt");
                        var extRef = new ExternalReference<TextContent>(fullLevelPath, input.ContentIdentity);
                        var built = ConcurrencyProbe.PauseDuring(
                            typeof(ScriptedPoolAProcessor),
                            () => context.BuildAsset<TextContent, string>(
                                extRef,
                                new ScriptedImporter { Script = "level_imp" },
                                new ScriptedProcessor { ConcurrencyLimit = 0, Script = "level_fanout" },
                                assetName: "shared_level_out"));

                        Thread.Sleep(20);

                        return $"HOLDER:{built.Filename}";
                    });

                ScriptedProcessor.Scripts["scene_caller"] = (input, context) =>
                {
                    holderEnteredPoolA.Wait(TimeSpan.FromSeconds(4));
                    var fullLevelPath = Path.Combine(context.ProjectDirectory, "level.txt");
                    var extRef = new ExternalReference<TextContent>(fullLevelPath, input.ContentIdentity);

                    var built = context.BuildAsset<TextContent, string>(
                        extRef,
                        new ScriptedImporter { Script = "level_imp" },
                        new ScriptedProcessor { ConcurrencyLimit = 0, Script = "level_fanout" },
                        assetName: "shared_level_out");

                    return $"SCENE:{built.Filename}";
                };

                using var workspace = new TempWorkspace();
                workspace.WriteSourceFile("mesh_holder.txt", "mesh");
                workspace.WriteSourceFile("scene_caller.txt", "scene");
                workspace.WriteSourceFile("level.txt", "level-data");

                var builder = new TestContentBuilder(() =>
                {
                    var collection = new ContentCollection();
                    collection.Include(
                        "mesh_holder.txt",
                        new TextImporter(),
                        new ScriptedPoolAProcessor { Script = "holder_a" });
                    collection.Include(
                        "scene_caller.txt",
                        new TextImporter(),
                        new ScriptedProcessor { ConcurrencyLimit = 0, Script = "scene_caller" });

                    return collection;
                });

                var buildTask = Task.Run(() => workspace.RunBuilder(builder, maxDegreeOfParallelism: 4));

                Assert.IsTrue(buildTask.Wait(TimeSpan.FromSeconds(5)), "Unlimited parent fan-out into limited child deadlocked!");
                Assert.IsTrue(buildTask.Result);
                Assert.AreEqual(1, ConcurrencyProbe.GetPeak(typeof(ScriptedPoolAProcessor)));
            }
            finally
            {
                ScriptedImporter.OnImport.Clear();
                ScriptedProcessor.Scripts.Clear();
            }
        }

        [Test]
        public void InterruptedBuild_CacheFlushedMidBuild_NextRunSkipsFinishedContent()
        {
            ScriptedProcessor.Scripts.Clear();
            using var releaseStuck = new ManualResetEventSlim(false);
            var processedFiles = new System.Collections.Concurrent.ConcurrentBag<string>();

            try
            {
                ScriptedProcessor.Scripts["record"] = (input, _) =>
                {
                    processedFiles.Add(Path.GetFileName(input.ContentIdentity.SourceFilename));

                    return input.Text;
                };

                ScriptedProcessor.Scripts["stuck"] = (input, _) =>
                {
                    Assert.IsTrue(releaseStuck.Wait(TimeSpan.FromSeconds(10)));

                    processedFiles.Add(Path.GetFileName(input.ContentIdentity.SourceFilename));

                    return input.Text;
                };

                using var workspace = new TempWorkspace();
                for (var i = 0; i < 4; i++)
                {
                    workspace.WriteSourceFile($"done_{i}.txt", $"done-{i}");
                }

                workspace.WriteSourceFile("stuck_0.txt", "stuck-0");
                workspace.WriteSourceFile("stuck_1.txt", "stuck-1");

                TestContentBuilder CreateBuilder() => new(() =>
                {
                    var collection = new ContentCollection();
                    collection.Include<WildcardRule>(
                        "done_*.txt",
                        () => new TextImporter(),
                        () => new ScriptedProcessor { ConcurrencyLimit = 0, Script = "record" });
                    collection.Include<WildcardRule>(
                        "stuck_*.txt",
                        () => new TextImporter(),
                        () => new ScriptedProcessor { ConcurrencyLimit = 0, Script = "stuck" });

                    return collection;
                });

                var firstBuilder = CreateBuilder();
                var firstBuild = Task.Run(() => workspace.RunBuilder(firstBuilder, maxDegreeOfParallelism: 8));

                var allDoneCached = SpinWait.SpinUntil(() =>
                    {
                        for (var i = 0; i < 4; i++)
                        {
                            if (firstBuilder.ContentCache.ReadContentFileCache(firstBuilder, $"Content/done_{i}.xnb") == null)
                            {
                                return false;
                            }
                        }

                        return true;
                    },
                    TimeSpan.FromSeconds(10));

                Assert.IsTrue(allDoneCached, "The done_*.txt files did not finish building.");

                // Simulate Ctrl+C while the stuck_*.txt files are still building.
                firstBuilder.FlushCacheOnInterrupt();

                var cacheFilePath = Path.Combine(workspace.IntermediateDirectory, "cache.yaml");
                var interruptedCache = File.ReadAllText(cacheFilePath);

                for (var i = 0; i < 4; i++)
                {
                    StringAssert.Contains($"done_{i}.xnb", interruptedCache);
                }

                StringAssert.DoesNotContain("stuck_", interruptedCache);

                releaseStuck.Set();

                Assert.IsTrue(firstBuild.Wait(TimeSpan.FromSeconds(10)));

                // The process would have terminated right after the interrupt flush, so restore the cache it left behind.
                File.WriteAllText(cacheFilePath, interruptedCache);

                processedFiles.Clear();

                Assert.IsTrue(workspace.RunBuilder(CreateBuilder(), maxDegreeOfParallelism: 8));

                CollectionAssert.AreEquivalent(new[] { "stuck_0.txt", "stuck_1.txt" }, processedFiles);
            }
            finally
            {
                releaseStuck.Set();
                ScriptedProcessor.Scripts.Clear();
            }
        }

        [Test]
        public void InterruptedBuild_ConcurrentCacheFlushesWhileContentIsCached_AllSucceed()
        {
            using var workspace = new TempWorkspace();
            workspace.WriteSourceFile("seed.txt", "seed");

            Func<IContentCollection> collectionFactory = () =>
            {
                var collection = new ContentCollection();
                collection.Include("seed.txt", new TextImporter(), new TextProcessor());

                return collection;
            };

            var builder = new TestContentBuilder(collectionFactory);

            Assert.IsTrue(workspace.RunBuilder(builder, maxDegreeOfParallelism: 1));

            var contentInfo = new ContentInfo("Content", true, new TextImporter(), new TextProcessor());
            var errors = new System.Collections.Concurrent.ConcurrentQueue<Exception>();

            // Interrupt flushes can race with the end-of-build flush and with content still being cached.
            Parallel.For(0, 64, new ParallelOptions { MaxDegreeOfParallelism = 8 }, i =>
            {
                try
                {
                    if (i % 2 == 0)
                    {
                        builder.ContentCache.FlushCache(builder);
                    }
                    else
                    {
                        var fileCache = builder.ContentCache.CreateContentFileCache(builder, contentInfo);
                        builder.ContentCache.WriteContentFileCache(builder, $"Content/extra_{i:D2}.xnb", fileCache);
                    }
                }
                catch (Exception ex)
                {
                    errors.Enqueue(ex);
                }
            });

            builder.ContentCache.FlushCache(builder);

            Assert.IsEmpty(errors, string.Join(Environment.NewLine, errors));

            var reloaded = new TestContentBuilder(collectionFactory)
            {
                Parameters = builder.Parameters,
            };
            reloaded.ContentCache.LoadCache(reloaded);

            Assert.IsNotNull(reloaded.ContentCache.ReadContentFileCache(reloaded, "Content/seed.xnb"));

            for (var i = 1; i < 64; i += 2)
            {
                Assert.IsNotNull(reloaded.ContentCache.ReadContentFileCache(reloaded, $"Content/extra_{i:D2}.xnb"));
            }

            CollectionAssert.IsEmpty(Directory.GetFiles(workspace.IntermediateDirectory, "cache.yaml.*.tmp"));
        }

        [Test]
        public void InterruptedBuild_ExceptionEscapingBatch_FlushesCacheAndSkipsCleanCache()
        {
            using var workspace = new TempWorkspace();
            workspace.WriteSourceFile("keep_me.txt", "keep");
            workspace.WriteSourceFile("item_a.txt", "a");
            workspace.WriteSourceFile("item_b.txt", "b");

            var seedBuilder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include("keep_me.txt", new TextImporter(), new TextProcessor());

                return collection;
            });

            Assert.IsTrue(workspace.RunBuilder(seedBuilder, maxDegreeOfParallelism: 1));

            var keepMeOutput = Path.Combine(workspace.OutputDirectory, "Content/keep_me.xnb").Sanitize();

            Assert.IsTrue(File.Exists(keepMeOutput));

            // keep_me.txt isn't part of this run, so a CleanCache would delete its output.
            var builder = new TestContentBuilder(() =>
            {
                var collection = new ContentCollection();
                collection.Include<WildcardRule>("item_*.txt",
                    () => new TextImporter(),
                    () => new TextProcessor());

                return collection;
            })
            {
                Logger = new ThrowOnSecondFileLogger(),
            };

            // With one worker, the first item finishes and the second one throws out of the batch.
            Assert.Throws<AggregateException>(() => workspace.RunBuilder(builder, maxDegreeOfParallelism: 1));

            // No item failed, so only the exception can be what skipped CleanCache.
            Assert.AreEqual(0u, builder.FailedToBuild);
            Assert.IsTrue(File.Exists(keepMeOutput), "CleanCache ran even though the batch was cut short.");

            var reloaded = new TestContentBuilder(() => new ContentCollection())
            {
                Parameters = builder.Parameters,
            };
            reloaded.ContentCache.LoadCache(reloaded);

            Assert.IsNotNull(reloaded.ContentCache.ReadContentFileCache(reloaded, "Content/keep_me.xnb"));

            var finishedItems = 0;
            foreach (var item in new[] { "Content/item_a.xnb", "Content/item_b.xnb" })
            {
                if (reloaded.ContentCache.ReadContentFileCache(reloaded, item) != null)
                {
                    finishedItems++;
                }
            }

            Assert.AreEqual(1, finishedItems, "The item that finished before the exception was not saved to the cache.");
        }

        [Test]
        public void ParallelBuild_ContentCompilerAndReflectiveWriter_ConcurrentStressTest()
        {
            var compiler = new ContentCompiler();
            var errorCount = 0;

            Parallel.For(0, 64, new ParallelOptions { MaxDegreeOfParallelism = 8 }, i =>
            {
                try
                {
                    using var memoryStream = new MemoryStream();

                    var payload = new TestContent
                    {
                        Id = i,
                        Title = $"Title_{i}",
                        Values = [i, i + 1, i + 2],
                        SharedChild = new SharedNode
                        {
                            Label = $"Shared_{i}",
                        },
                    };

                    compiler.Compile(
                        memoryStream,
                        payload,
                        TargetPlatform.DesktopGL,
                        Microsoft.Xna.Framework.Graphics.GraphicsProfile.Reach,
                        compressContent: false,
                        rootDirectory: Directory.GetCurrentDirectory(),
                        referenceRelocationPath: Directory.GetCurrentDirectory());

                    Assert.Greater(memoryStream.ToArray().Length, 0);
                }
                catch (Exception ex)
                {
                    Interlocked.Increment(ref errorCount);
                    TestContext.WriteLine(ex);
                }
            });

            Assert.AreEqual(0, errorCount);
        }
    }
}
