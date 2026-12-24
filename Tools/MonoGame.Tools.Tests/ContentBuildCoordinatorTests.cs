// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

#nullable enable

using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.Xna.Framework.Content.Pipeline;
using MonoGame.Framework.Content.Pipeline.Builder;
using NUnit.Framework;

namespace MonoGame.Tests.ContentPipeline;

[TestFixture]
public class ContentBuildCoordinatorTests
{
    #region Test Structures and helpers

    private static readonly TimeSpan TestTimeout = TimeSpan.FromSeconds(5);

    private sealed class StubFileCache(string id) : IContentFileCache
    {
        public string Id { get; } = id;

        public void AddDependency(ContentBuilder builder, string dependencyPath)
        {
        }

        public void AddDependency(ContentBuilder builder, IContentFileCache fileCache)
        {
        }

        public void AddOutputFile(ContentBuilder builder, string outputPath)
        {
        }

        public bool IsValid(ContentBuilder builder, ContentInfo info) => true;
    }

    private class TestJobA(ushort limit) : IConcurrentJob
    {
        public ushort ConcurrencyLimit { get; set; } = limit;
    }

    private sealed class DerivedTestJobA(ushort limit) : TestJobA(limit);

    private sealed class TestJobB(ushort limit) : IConcurrentJob
    {
        public ushort ConcurrencyLimit { get; set; } = limit;
    }

    private sealed class TestJobC(ushort limit) : IConcurrentJob
    {
        public ushort ConcurrencyLimit { get; set; } = limit;
    }

    private sealed class ConcurrencyTracker
    {
        private int _active;
        private int _peak;

        public int Active => Volatile.Read(ref _active);

        public int Peak => Volatile.Read(ref _peak);

        public void Enter()
        {
            var current = Interlocked.Increment(ref _active);
            while (true)
            {
                var peak = Volatile.Read(ref _peak);
                if (current <= peak)
                {
                    break;
                }

                if (Interlocked.CompareExchange(ref _peak, current, peak) == peak)
                {
                    break;
                }
            }
        }

        public void Exit()
        {
            Interlocked.Decrement(ref _active);
        }

        public TResult Track<TResult>(Func<TResult> action)
        {
            Enter();
            try
            {
                return action();
            }
            finally
            {
                Exit();
            }
        }

        public TResult PauseWhileWaiting<TResult>(Func<TResult> waitAction)
        {
            Exit();
            try
            {
                return waitAction();
            }
            finally
            {
                Enter();
            }
        }
    }

    private static void StartDedicatedThread(Action action, out Thread thread, out Task completion)
    {
        var tcs = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        thread = new Thread(() =>
        {
            try
            {
                action();
                tcs.SetResult();
            }
            catch (Exception ex)
            {
                tcs.SetException(ex);
            }
        })
        {
            IsBackground = true,
        };

        completion = tcs.Task;
        thread.Start();
    }

    private static void WaitForThreadBlocked(Thread thread)
    {
        var blocked = SpinWait.SpinUntil(
            () => (thread.ThreadState & ThreadState.WaitSleepJoin) != 0,
            TestTimeout);

        Assert.IsTrue(blocked, "Expected worker thread to enter WaitSleepJoin state within timeout.");
    }

    #endregion Test structures and helpers

    [Test]
    public void RunBatch_EnforcesMaxDegreeOfParallelism_AndProcessesEveryItemOnce()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var items = Enumerable.Range(0, 18).ToArray();
        var tracker = new ConcurrencyTracker();
        var processed = new ConcurrentBag<int>();
        using var initialWaveBarrier = new Barrier(3);
        var barrierParticipants = 0;

        coordinator.RunBatch(items, maxDegreeOfParallelism: 3, item =>
        {
            tracker.Track(() =>
            {
                if (Interlocked.Increment(ref barrierParticipants) <= 3)
                {
                    Assert.IsTrue(initialWaveBarrier.SignalAndWait(TestTimeout));
                }

                processed.Add(item);
                return 0;
            });
        });

        Assert.AreEqual(3, tracker.Peak);
        Assert.AreEqual(0, tracker.Active);
        CollectionAssert.AreEquivalent(items, processed);
    }

    [Test]
    public void RunBatch_CachesSingleFlightResultsWithinBatch_AndClearsBatchCacheOnExitAndException()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var expectedCache = new StubFileCache("shared-cache");
        var executeCount = 0;
        var sharedResults = new List<ContentBuildCoordinator.BuildResult>();

        coordinator.RunBatch([0, 1], maxDegreeOfParallelism: 1, _ =>
        {
            coordinator.RunSingleFlight(
                "shared.txt",
                "Content/shared.xnb",
                buildHash: 1234,
                executeBuild: () =>
                {
                    Interlocked.Increment(ref executeCount);
                    return expectedCache;
                },
                onSharedResult: result =>
                {
                    sharedResults.Add(result);
                });
        });

        Assert.AreEqual(1, executeCount);
        Assert.AreEqual(1, sharedResults.Count);
        Assert.AreEqual("shared.txt", sharedResults[0].RelativeSourcePath);
        Assert.AreEqual(1234, sharedResults[0].BuildHash);
        Assert.AreSame(expectedCache, sharedResults[0].FileCache);
        Assert.IsFalse(sharedResults[0].Failed);

        // Outside RunBatch, batch cache must be cleared so the next build executes fresh.
        var standaloneSharedCount = 0;
        coordinator.RunSingleFlight(
            "shared.txt",
            "Content/shared.xnb",
            buildHash: 1234,
            executeBuild: () =>
            {
                Interlocked.Increment(ref executeCount);
                return expectedCache;
            },
            onSharedResult: _ => standaloneSharedCount++);

        Assert.AreEqual(2, executeCount);
        Assert.AreEqual(0, standaloneSharedCount);

        // Verify batch cache is also cleared when an exception escapes RunBatch.
        var failingBatchExecutions = 0;
        Assert.Throws<AggregateException>(() =>
        {
            coordinator.RunBatch([0, 1], maxDegreeOfParallelism: 1, step =>
            {
                if (step == 0)
                {
                    coordinator.RunSingleFlight(
                        "before_throw.txt",
                        "Content/before_throw.xnb",
                        buildHash: 99,
                        executeBuild: () =>
                        {
                            Interlocked.Increment(ref failingBatchExecutions);
                            return expectedCache;
                        },
                        onSharedResult: _ => { });
                }
                else
                {
                    throw new InvalidOperationException("Simulated batch abort.");
                }
            });
        });

        Assert.AreEqual(1, failingBatchExecutions);

        coordinator.RunSingleFlight(
            "before_throw.txt",
            "Content/before_throw.xnb",
            buildHash: 99,
            executeBuild: () =>
            {
                Interlocked.Increment(ref failingBatchExecutions);
                return expectedCache;
            },
            onSharedResult: _ =>
                Assert.Fail("Batch cache should have been cleared in finally."));

        Assert.AreEqual(2, failingBatchExecutions);
    }

    [Test]
    public void RunSingleFlight_ConcurrentCallersForSamePath_ExecutesOnceAndDeliversResultToAllWaiters()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var expectedCache = new StubFileCache("winner-cache");
        var executeCount = 0;
        var waiterResults = new ConcurrentBag<ContentBuildCoordinator.BuildResult>();

        using var ownerEntered = new ManualResetEventSlim(false);
        using var allowOwnerExit = new ManualResetEventSlim(false);

        var waiterCount = 5;
        using var waitersApproaching = new CountdownEvent(waiterCount);

        StartDedicatedThread(() =>
            {
                coordinator.RunSingleFlight(
                    "asset.txt",
                    "Content/asset.xnb",
                    buildHash: 777,
                    executeBuild: () =>
                    {
                        Interlocked.Increment(ref executeCount);
                        ownerEntered.Set();
                        Assert.IsTrue(allowOwnerExit.Wait(TestTimeout));
                        return expectedCache;
                    },
                    onSharedResult: _ =>
                        Assert.Fail("Owner must not invoke onSharedResult."));
            },
            out _,
            out var ownerCompletion);

        Assert.IsTrue(ownerEntered.Wait(TestTimeout));

        var waiterThreads = new Thread[waiterCount];
        var waiterCompletions = new Task[waiterCount];
        for (var i = 0; i < waiterCount; i++)
        {
            StartDedicatedThread(() =>
                {
                    waitersApproaching.Signal();

                    coordinator.RunSingleFlight(
                        "asset.txt",
                        "Content/asset.xnb",
                        buildHash: 777,
                        executeBuild: () =>
                        {
                            Interlocked.Increment(ref executeCount);
                            return new StubFileCache("unexpected");
                        },
                        onSharedResult: waiterResults.Add);
                },
                out waiterThreads[i],
                out waiterCompletions[i]);
        }

        Assert.IsTrue(waitersApproaching.Wait(TestTimeout));

        for (var i = 0; i < waiterCount; i++)
        {
            WaitForThreadBlocked(waiterThreads[i]);
        }

        allowOwnerExit.Set();

        Assert.IsTrue(Task.WaitAll([ownerCompletion, .. waiterCompletions], TestTimeout));
        Assert.AreEqual(1, executeCount);
        Assert.AreEqual(waiterCount, waiterResults.Count);

        foreach (var result in waiterResults)
        {
            Assert.AreEqual("asset.txt", result.RelativeSourcePath);
            Assert.AreEqual(777, result.BuildHash);
            Assert.AreSame(expectedCache, result.FileCache);
            Assert.IsFalse(result.Failed);
        }
    }

    [Test]
    public void RunSingleFlight_PathComparer_HonorsCaseSensitivityConfiguration()
    {
        // Case-insensitive coordinator deduplicates paths differing only by case
        // and forwards the winner's RelativeSourcePath + BuildHash for collision checks.
        var insensitiveCoordinator = new ContentBuildCoordinator(StringComparer.OrdinalIgnoreCase);
        using var ownerEntered = new ManualResetEventSlim(false);
        using var allowOwnerExit = new ManualResetEventSlim(false);
        using var waiterApproaching = new ManualResetEventSlim(false);
        ContentBuildCoordinator.BuildResult? capturedWaiterResult = null;
        var insensitiveExecutions = 0;

        StartDedicatedThread(() =>
            {
                insensitiveCoordinator.RunSingleFlight(
                    "DirA/SharedAsset.txt",
                    "Content/SharedAsset.xnb",
                    buildHash: 101,
                    executeBuild: () =>
                    {
                        Interlocked.Increment(ref insensitiveExecutions);
                        ownerEntered.Set();

                        Assert.IsTrue(allowOwnerExit.Wait(TestTimeout));

                        return new StubFileCache("insensitive");
                    },
                    onSharedResult: _ => { });
            },
            out _,
            out var ownerTask);

        Assert.IsTrue(ownerEntered.Wait(TestTimeout));

        StartDedicatedThread(() =>
            {
                waiterApproaching.Set();

                insensitiveCoordinator.RunSingleFlight(
                    "DirB/sharedasset.txt",
                    "content/sharedasset.xnb",
                    buildHash: 202,
                    executeBuild: () =>
                    {
                        Interlocked.Increment(ref insensitiveExecutions);

                        return null;
                    },
                    onSharedResult: result => capturedWaiterResult = result);
            },
            out var waiterThread,
            out var waiterTask);

        Assert.IsTrue(waiterApproaching.Wait(TestTimeout));

        WaitForThreadBlocked(waiterThread);
        allowOwnerExit.Set();

        Assert.IsTrue(Task.WaitAll([ownerTask, waiterTask], TestTimeout));
        Assert.AreEqual(1, insensitiveExecutions);
        Assert.IsTrue(capturedWaiterResult.HasValue);
        Assert.AreEqual("DirA/SharedAsset.txt", capturedWaiterResult!.Value.RelativeSourcePath);
        Assert.AreEqual(101, capturedWaiterResult.Value.BuildHash);

        // Case-sensitive coordinator runs paths differing by case concurrently as distinct flights.
        var sensitiveCoordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        using var concurrentBarrier = new Barrier(2);
        var sensitiveExecutions = 0;

        StartDedicatedThread(() =>
            {
                sensitiveCoordinator.RunSingleFlight(
                    "DirA/SharedAsset.txt",
                    "Content/SharedAsset.xnb",
                    buildHash: 101,
                    executeBuild: () =>
                    {
                        Interlocked.Increment(ref sensitiveExecutions);
                        Assert.IsTrue(concurrentBarrier.SignalAndWait(TestTimeout));

                        return null;
                    },
                    onSharedResult: _ =>
                        Assert.Fail("Expected independent flight for distinct casing."));
            },
            out _,
            out var sensitiveUpperTask);

        StartDedicatedThread(() =>
            {
                sensitiveCoordinator.RunSingleFlight(
                    "DirB/sharedasset.txt",
                    "content/sharedasset.xnb",
                    buildHash: 202,
                    executeBuild: () =>
                    {
                        Interlocked.Increment(ref sensitiveExecutions);
                        Assert.IsTrue(concurrentBarrier.SignalAndWait(TestTimeout));

                        return null;
                    },
                    onSharedResult: _ =>
                        Assert.Fail("Expected independent flight for distinct casing."));
            },
            out _,
            out var sensitiveLowerTask);

        Assert.IsTrue(Task.WaitAll([sensitiveUpperTask, sensitiveLowerTask], TestTimeout));
        Assert.AreEqual(2, sensitiveExecutions);
    }

    [Test]
    public void RunSingleFlight_WhenOwnerThrows_DeliversFailedResultToWaitersAndBatch_AndCleansUpState()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        using var ownerEntered = new ManualResetEventSlim(false);
        using var allowOwnerThrow = new ManualResetEventSlim(false);
        using var waiterApproaching = new ManualResetEventSlim(false);

        var executeCount = 0;
        var observedResults = new ConcurrentQueue<ContentBuildCoordinator.BuildResult>();
        Exception? ownerException = null;
        Thread? waiterThread = null;

        var batchTask = Task.Run(() =>
        {
            coordinator.RunBatch([0, 1], maxDegreeOfParallelism: 2, item =>
            {
                if (item == 0)
                {
                    try
                    {
                        coordinator.RunSingleFlight(
                            "broken.txt",
                            "Content/broken.xnb",
                            buildHash: 55,
                            executeBuild: () =>
                            {
                                Interlocked.Increment(ref executeCount);
                                ownerEntered.Set();
                                Assert.IsTrue(allowOwnerThrow.Wait(TestTimeout));
                                throw new InvalidContentException("Simulated owner failure.");
                            },
                            onSharedResult: _ =>
                                Assert.Fail("Owner must not receive onSharedResult."));
                    }
                    catch (InvalidContentException ex)
                    {
                        ownerException = ex;
                    }
                }
                else
                {
                    Assert.IsTrue(ownerEntered.Wait(TestTimeout));
                    waiterThread = Thread.CurrentThread;
                    waiterApproaching.Set();

                    coordinator.RunSingleFlight(
                        "broken.txt",
                        "Content/broken.xnb",
                        buildHash: 55,
                        executeBuild: () =>
                        {
                            Interlocked.Increment(ref executeCount);
                            return null;
                        },
                        onSharedResult: observedResults.Enqueue);

                    // Subsequent sequential request in the same batch should reuse the cached failde BuildResult.
                    coordinator.RunSingleFlight(
                        "broken.txt",
                        "Content/broken.xnb",
                        buildHash: 55,
                        executeBuild: () =>
                        {
                            Interlocked.Increment(ref executeCount);
                            return null;
                        },
                        onSharedResult: observedResults.Enqueue);
                }
            });
        });

        Assert.IsTrue(waiterApproaching.Wait(TestTimeout));
        Assert.IsNotNull(waiterThread);

        WaitForThreadBlocked(waiterThread!);
        allowOwnerThrow.Set();

        Assert.IsTrue(batchTask.Wait(TestTimeout));
        Assert.IsNotNull(ownerException);
        Assert.AreEqual(1, executeCount);
        Assert.AreEqual(2, observedResults.Count);

        foreach (var result in observedResults)
        {
            Assert.AreEqual("broken.txt", result.RelativeSourcePath);
            Assert.AreEqual(55, result.BuildHash);
            Assert.IsNull(result.FileCache);
            Assert.IsTrue(result.Failed);
        }

        // After the batch exits, _inFlightByPath and _batchResultsInCurrentRun are clean so a retry succeeds.
        var recoveredCache = new StubFileCache("recovered");
        IContentFileCache? returnedCache = null;
        coordinator.RunSingleFlight(
            "broken.txt",
            "Content/broken.xnb",
            buildHash: 55,
            executeBuild: () =>
            {
                Interlocked.Increment(ref executeCount);
                returnedCache = recoveredCache;
                return recoveredCache;
            },
            onSharedResult: _ =>
                Assert.Fail("Retry outside batch should execute fresh."));

        Assert.AreEqual(2, executeCount);
        Assert.AreSame(recoveredCache, returnedCache);
    }

    [Test]
    public void RunInMemoryBuild_CircularDependency_DetectsCycleByDestinationOrKey_AndRestoresStackOnUnwind()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);

        var outerResult = coordinator.RunInMemoryBuild("Content/a.xnb", "a.txt#1", () =>
        {
            // Matching buildStackKey throws PipelineException even if relativeDstPath differs.
            Assert.Throws<PipelineException>(() =>
            {
                coordinator.RunInMemoryBuild("Content/custom_a.xnb", "a.txt#1", () => 0);
            });

            // Matching relativeDstPath against active buildStackKey also throws PipelineException.
            Assert.Throws<PipelineException>(() =>
            {
                coordinator.RunInMemoryBuild("a.txt#1", "other_key#2", () => 0);
            });

            // Non-cyclic sibling dependency succeeds after caught cycle exception.
            return coordinator.RunInMemoryBuild("Content/b.xnb", "b.txt#2", () => 42);
        });

        Assert.AreEqual(42, outerResult);

        // Mixed RunSingleFlight -> RunInMemoryBuild cycle on the same destination path throws PipelineException.
        coordinator.RunSingleFlight(
            "a.txt",
            "Content/a.xnb",
            buildHash: 1,
            executeBuild: () =>
            {
                Assert.Throws<PipelineException>(() =>
                {
                    coordinator.RunInMemoryBuild("Content/a.xnb", "a.txt#1", () => 0);
                });

                return null;
            },
            onSharedResult: _ => { });

        // Stack was restored cleanly after outer calls completed.
        var repeatResult = coordinator.RunInMemoryBuild("Content/a.xnb",
            "a.txt#1",
            () => 99);

        Assert.AreEqual(99, repeatResult);
    }

    [Test]
    public void RunSingleFlight_CircularDependency_SameFlowAndThreeThreadCycle_ThrowsPipelineExceptionWithoutDeadlock()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);

        // Direct self-cycle (A -> A) and two-hop same-flow cycle (A -> B -> A).
        Assert.Throws<PipelineException>(() =>
        {
            coordinator.RunSingleFlight(
                "a.txt",
                "Content/a.xnb",
                buildHash: 1,
                executeBuild: () =>
                {
                    coordinator.RunSingleFlight(
                        "b.txt",
                        "Content/b.xnb",
                        buildHash: 2,
                        executeBuild: () =>
                        {
                            coordinator.RunSingleFlight(
                                "a.txt",
                                "Content/a.xnb",
                                buildHash: 1,
                                executeBuild: () => null,
                                onSharedResult: _ => { });
                            return null;
                        },
                        onSharedResult: _ => { });

                    return null;
                },
                onSharedResult: _ => { });
        });

        // Three-thread transitive cycle: T1 (A -> B), T2 (B -> C), T3 (C -> A).
        using var allOwnedBarrier = new Barrier(3);
        var pipelineExceptions = 0;

        void RunNode(string ownSrc, string ownDst, string depSrc, string depDst)
        {
            try
            {
                coordinator.RunSingleFlight(
                    ownSrc,
                    ownDst,
                    buildHash: 1,
                    executeBuild: () =>
                    {
                        Assert.IsTrue(allOwnedBarrier.SignalAndWait(TestTimeout));
                        coordinator.RunSingleFlight(
                            depSrc,
                            depDst,
                            buildHash: 1,
                            executeBuild: () => null,
                            onSharedResult: shared =>
                            {
                                if (shared.Failed)
                                {
                                    throw new InvalidOperationException("Upstream cyclic dependency failed.");
                                }
                            });

                        return null;
                    },
                    onSharedResult: _ => { });
            }
            catch (PipelineException)
            {
                Interlocked.Increment(ref pipelineExceptions);
            }
            catch (InvalidOperationException)
            {
                // Expected for the waiting threads unwinding after the cycle breaker fails.
            }
        }

        StartDedicatedThread(() => RunNode("a.txt", "Content/a.xnb", "b.txt", "Content/b.xnb"),
            out _,
            out var t1);
        StartDedicatedThread(() => RunNode("b.txt", "Content/b.xnb", "c.txt", "Content/c.xnb"),
            out _,
            out var t2);
        StartDedicatedThread(() => RunNode("c.txt", "Content/c.xnb", "a.txt", "Content/a.xnb"),
            out _,
            out var t3);

        Assert.IsTrue(Task.WaitAll([t1, t2, t3], TestTimeout), "Three-thread circular dependency deadlocked!");
        Assert.GreaterOrEqual(pipelineExceptions, 1);

        // Verify coordinator state was cleaned up so all three paths can build afterwards.
        var cleanBuilds = 0;
        foreach (var path in new[] { "Content/a.xnb", "Content/b.xnb", "Content/c.xnb" })
        {
            coordinator.RunSingleFlight(
                "clean.txt",
                path,
                buildHash: 10,
                executeBuild: () =>
                {
                    cleanBuilds++;
                    return null;
                },
                onSharedResult: _ => { });
        }

        Assert.AreEqual(3, cleanBuilds);
    }

    [Test]
    public void RunSingleFlight_CircularDependency_AsyncLocalChildThreadFanOut_DetectsCycleWithoutDeadlock()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        using var aStarted = new ManualResetEventSlim(false);
        using var bStarted = new ManualResetEventSlim(false);
        using var t2ApproachingA = new ManualResetEventSlim(false);

        Thread? t2Ref = null;
        Exception? childException = null;

        StartDedicatedThread(() =>
            {
                coordinator.RunSingleFlight(
                    "a.txt",
                    "Content/a.xnb",
                    buildHash: 1,
                    executeBuild: () =>
                    {
                        aStarted.Set();
                        Assert.IsTrue(bStarted.Wait(TestTimeout));
                        Assert.IsTrue(t2ApproachingA.Wait(TestTimeout));
                        WaitForThreadBlocked(t2Ref!);

                        // Spawn a child thread inheriting AsyncLocal _activeBuildStack = { "Content/a.xnb" }
                        // with a distinct ManagedThreadId from T1, requesting "Content/b.xnb" (owned by T2, which waits on "Content/a.xnb").
                        StartDedicatedThread(() =>
                            {
                                try
                                {
                                    coordinator.RunSingleFlight(
                                        "b.txt",
                                        "Content/b.xnb",
                                        buildHash: 2,
                                        executeBuild: () => null,
                                        onSharedResult: _ => { });
                                }
                                catch (Exception ex)
                                {
                                    childException = ex;
                                }
                            },
                            out _,
                            out var childTask);

                        Assert.IsTrue(childTask.Wait(TestTimeout), "AsyncLocal fan-out cycle deadlocked!");
                        return null;
                    },
                    onSharedResult: _ => { });
            },
            out _,
            out var t1Task);

        StartDedicatedThread(() =>
            {
                Assert.IsTrue(aStarted.Wait(TestTimeout));
                coordinator.RunSingleFlight(
                    "b.txt",
                    "Content/b.xnb",
                    buildHash: 2,
                    executeBuild: () =>
                    {
                        bStarted.Set();
                        t2ApproachingA.Set();
                        coordinator.RunSingleFlight(
                            "a.txt",
                            "Content/a.xnb",
                            buildHash: 1,
                            executeBuild: () => null,
                            onSharedResult: _ => { });
                        return null;
                    },
                    onSharedResult: _ => { });
            },
            out t2Ref,
            out var t2Task);

        Assert.IsTrue(Task.WaitAll([t1Task, t2Task], TestTimeout));
        Assert.IsInstanceOf<PipelineException>(childException);
    }

    [Test]
    public void RunSingleFlight_PathCycleGatedByLimitedJob_BreaksPoolWaitAndThrowsPipelineExcpeption()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var activeInPoolA = new ConcurrencyTracker();
        using var bothFlightsOwned = new Barrier(2);
        var pipelineExceptions = 0;

        void RunGatedNode(string ownSrc, string ownDst, string depSrc, string depDst)
        {
            try
            {
                coordinator.RunSingleFlight(
                    ownSrc,
                    ownDst,
                    buildHash: 1,
                    executeBuild: () =>
                    {
                        Assert.IsTrue(bothFlightsOwned.SignalAndWait(TestTimeout));

                        coordinator.RunConcurrentJob(new TestJobA(1), () =>
                            activeInPoolA.Track(() =>
                            {
                                return activeInPoolA.PauseWhileWaiting(() =>
                                {
                                    coordinator.RunSingleFlight(
                                        depSrc,
                                        depDst,
                                        buildHash: 1,
                                        executeBuild: () => null,
                                        onSharedResult: shared =>
                                        {
                                            if (shared.Failed)
                                            {
                                                throw new InvalidOperationException("Upstream cyclic dependency failed.");
                                            }
                                        });

                                    return 0;
                                });
                            }));

                        return null;
                    },
                    onSharedResult: _ => { }
                    );
            }
            catch (PipelineException)
            {
                Interlocked.Increment(ref pipelineExceptions);
            }
            catch (InvalidOperationException)
            {
                // Expected for the thread that acquired TestJobA first:
                // It receives the other threads failed BuildResult,
                // after that thread borrowed the pool and detected the cycle,
                // and the onSharedResult callback throws this exception.
            }
        }

        StartDedicatedThread(() => RunGatedNode("a.txt",
                "Content/a.xnb",
                "b.txt",
                "Content/b.xnb"),
            out _,
            out var t1);

        StartDedicatedThread(() => RunGatedNode("b.txt",
                "Content/b.xnb",
                "a.txt",
                "Content/a.xnb"),
            out _,
            out var t2);

        Assert.IsTrue(Task.WaitAll([t1, t2], TestTimeout), "Circular dependency inside a job with ConcurrencyLimit = 1 timed out instead of throwing PipelineException!");
        Assert.AreEqual(1, pipelineExceptions);
        Assert.AreEqual(1, activeInPoolA.Peak);
    }

    [Test]
    public void RunConcurrentJob_ZeroLimit_AllowsUnboundedConcurrentExecution()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        const int workerCount = 4;
        using var simultaneousBarrier = new Barrier(workerCount);
        var tasks = new Task[workerCount];

        for (var i = 0; i < workerCount; i++)
        {
            StartDedicatedThread(() =>
                {
                    var value = coordinator.RunConcurrentJob(new TestJobA(0), () =>
                    {
                        Assert.IsTrue(simultaneousBarrier.SignalAndWait(TestTimeout));

                        return 123;
                    });

                    Assert.AreEqual(123, value);
                },
                out _,
                out tasks[i]);
        }

        Assert.IsTrue(Task.WaitAll(tasks, TestTimeout));
    }

    [Test]
    public void RunConcurrentJob_PositiveLimit_EnforcesCapPerConcreteType_AndIsolatesDerivedTypes()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var baseTracker = new ConcurrencyTracker();

        using var twoBaseHoldersEntered = new CountdownEvent(2);
        using var releaseBaseHolders = new ManualResetEventSlim(false);
        using var thirdBaseApproaching = new ManualResetEventSlim(false);
        var thirdBaseEntered = 0;

        Task StartBaseWorker()
        {
            StartDedicatedThread(() =>
                {
                    coordinator.RunConcurrentJob(new TestJobA(2), () =>
                        baseTracker.Track(() =>
                        {
                            twoBaseHoldersEntered.Signal();
                            Assert.IsTrue(releaseBaseHolders.Wait(TestTimeout));

                            return 1;
                        }));
                },
                out _,
                out var task);

            return task;
        }

        var t1 = StartBaseWorker();
        var t2 = StartBaseWorker();

        Assert.IsTrue(twoBaseHoldersEntered.Wait(TestTimeout));
        Assert.AreEqual(2, baseTracker.Active);

        // 3rd TestJobA(2) caller must block while 2 holders are active.
        StartDedicatedThread(() =>
            {
                thirdBaseApproaching.Set();
                coordinator.RunConcurrentJob(new TestJobA(2), () =>
                    baseTracker.Track(() =>
                    {
                        Interlocked.Exchange(ref thirdBaseEntered, 1);

                        return 1;
                    }));
            },
            out var thirdThread,
            out var t3);

        Assert.IsTrue(thirdBaseApproaching.Wait(TestTimeout));
        WaitForThreadBlocked(thirdThread);
        Assert.AreEqual(0, Volatile.Read(ref thirdBaseEntered));

        // DerivedTestJobA has a distinct concrete Type and must NOT be blocked by TestJobA's full pool.
        StartDedicatedThread(() =>
            {
                var derivedResult = coordinator.RunConcurrentJob(new DerivedTestJobA(1), () => 77);

                Assert.AreEqual(77, derivedResult);
            },
            out _,
            out var derivedTask);

        Assert.IsTrue(derivedTask.Wait(TestTimeout), "Derived concrete job type should have an isolated pool.");

        releaseBaseHolders.Set();

        Assert.IsTrue(Task.WaitAll([t1, t2, t3], TestTimeout));
        Assert.AreEqual(1, Volatile.Read(ref thirdBaseEntered));
        Assert.AreEqual(2, baseTracker.Peak);
    }

    [Test]
    public void RunConcurrentJob_MixedLimitsForSameType_HonorsMinimumOfActiveAndIncomingLimits()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);

        // Case 1: Active holder has limit 3, incoming caller has limit 1 -> incoming must block until pool drains.
        using (var holderEntered = new ManualResetEventSlim(false))
        using (var releaseHolder = new ManualResetEventSlim(false))
        using (var incomingApproaching = new ManualResetEventSlim(false))
        {
            var incomingEntered = 0;

            StartDedicatedThread(() =>
                {
                    coordinator.RunConcurrentJob(new TestJobA(3), () =>
                    {
                        holderEntered.Set();
                        Assert.IsTrue(releaseHolder.Wait(TestTimeout));
                        return 0;
                    });
                },
                out _,
                out var holderTask);

            Assert.IsTrue(holderEntered.Wait(TestTimeout));

            StartDedicatedThread(() =>
                {
                    incomingApproaching.Set();
                    coordinator.RunConcurrentJob(new TestJobA(1), () =>
                    {
                        Interlocked.Exchange(ref incomingEntered, 1);
                        return 0;
                    });
                },
                out var incomingThread,
                out var incomingTask);

            Assert.IsTrue(incomingApproaching.Wait(TestTimeout));

            WaitForThreadBlocked(incomingThread);

            Assert.AreEqual(0, Volatile.Read(ref incomingEntered));

            releaseHolder.Set();

            Assert.IsTrue(Task.WaitAll([holderTask, incomingTask], TestTimeout));
            Assert.AreEqual(1, Volatile.Read(ref incomingEntered));
        }

        // Case 2: Active holder has limit 1, incoming caller has limit 3 -> incoming must block until limit-1 holder exits.
        using (var holderEntered = new ManualResetEventSlim(false))
        using (var releaseHolder = new ManualResetEventSlim(false))
        using (var incomingApproaching = new ManualResetEventSlim(false))
        {
            var incomingEntered = 0;

            StartDedicatedThread(() =>
                {
                    coordinator.RunConcurrentJob(new TestJobA(1), () =>
                    {
                        holderEntered.Set();
                        Assert.IsTrue(releaseHolder.Wait(TestTimeout));

                        return 0;
                    });
                },
                out _,
                out var holderTask);

            Assert.IsTrue(holderEntered.Wait(TestTimeout));

            StartDedicatedThread(() =>
                {
                    incomingApproaching.Set();
                    coordinator.RunConcurrentJob(new TestJobA(3), () =>
                    {
                        Interlocked.Exchange(ref incomingEntered, 1);

                        return 0;
                    });
                },
                out var incomingThread,
                out var incomingTask);

            Assert.IsTrue(incomingApproaching.Wait(TestTimeout));

            WaitForThreadBlocked(incomingThread);

            Assert.AreEqual(0, Volatile.Read(ref incomingEntered));

            releaseHolder.Set();

            Assert.IsTrue(Task.WaitAll([holderTask, incomingTask], TestTimeout));
            Assert.AreEqual(1, Volatile.Read(ref incomingEntered));
        }
    }

    [Test]
    public void RunConcurrentJob_Reentrancy_BypassesWhileHeld_RethrottlesAfterRelease_AndCleansUpOnException()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        using var allowLingeringChildToRun = new ManualResetEventSlim(false);
        using var lingeringChildApproaching = new ManualResetEventSlim(false);
        Thread? lingeringChildThread = null;
        Task? lingeringChildTask = null;
        var lingeringChildEntered = 0;

        // 1. Same-thread recursion and active AsyncLocal child bypass pool while parent holder is unreleased.
        var nestedResult = coordinator.RunConcurrentJob(new TestJobA(1), () =>
        {
            var sameThreadInner = coordinator.RunConcurrentJob(new TestJobA(1), () => 10);

            var activeChildTask = Task.Run(() =>
                coordinator.RunConcurrentJob(new TestJobA(1), () => 32));

            Assert.IsTrue(activeChildTask.Wait(TestTimeout));

            // Also start a lingering child thread inheriting this AsyncLocal _heldHolders,
            // gated until after this outer job returns and marks holder.Released = true.
            StartDedicatedThread(() =>
                {
                    Assert.IsTrue(allowLingeringChildToRun.Wait(TestTimeout));
                    lingeringChildApproaching.Set();
                    coordinator.RunConcurrentJob(new TestJobA(1), () =>
                    {
                        Interlocked.Exchange(ref lingeringChildEntered, 1);

                        return 0;
                    });
                },
                out lingeringChildThread,
                out lingeringChildTask);

            return sameThreadInner + activeChildTask.Result;
        });

        Assert.AreEqual(42, nestedResult);

        // 2. Now that the parent released its holder, acquire TestJobA(1) on a new sibling thread
        // and verify the lingering child does NOT bypass throttling anymore.
        using var siblingEntered = new ManualResetEventSlim(false);
        using var releaseSibling = new ManualResetEventSlim(false);

        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobA(1), () =>
                {
                    siblingEntered.Set();
                    Assert.IsTrue(releaseSibling.Wait(TestTimeout));

                    return 0;
                });
            },
            out _,
            out var siblingTask);

        Assert.IsTrue(siblingEntered.Wait(TestTimeout));

        allowLingeringChildToRun.Set();

        Assert.IsTrue(lingeringChildApproaching.Wait(TestTimeout));

        WaitForThreadBlocked(lingeringChildThread!);

        Assert.AreEqual(0, Volatile.Read(ref lingeringChildEntered));

        releaseSibling.Set();

        Assert.IsTrue(Task.WaitAll([siblingTask, lingeringChildTask!], TestTimeout));
        Assert.AreEqual(1, Volatile.Read(ref lingeringChildEntered));

        // 3. Throwing inside action releases the pool slot cleanly.
        Assert.Throws<InvalidOperationException>(() =>
        {
            coordinator.RunConcurrentJob<int>(new TestJobA(1),
                () => throw new InvalidOperationException("Simulated job failure."));
        });

        var postExceptionValue = coordinator.RunConcurrentJob(new TestJobA(1), () => 88);

        Assert.AreEqual(88, postExceptionValue);
    }

    [Test]
    public void RunConcurrentJob_ThreePoolDeadlockCycle_BreaksDeadlockWithoutConcurrentPoolExecution()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var trackerA = new ConcurrencyTracker();
        var trackerB = new ConcurrencyTracker();
        var trackerC = new ConcurrencyTracker();
        using var allHoldingOuter = new Barrier(3);

        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobA(1), () =>
                    trackerA.Track(() =>
                    {
                        Assert.IsTrue(allHoldingOuter.SignalAndWait(TestTimeout));
                        return trackerA.PauseWhileWaiting(() =>
                            coordinator.RunConcurrentJob(new TestJobB(1), () =>
                                trackerB.Track(() =>
                                {
                                    Thread.Sleep(10);

                                    return 1;
                                })));
                    }));
            },
            out _,
            out var t1);

        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobB(1), () =>
                    trackerB.Track(() =>
                    {
                        Assert.IsTrue(allHoldingOuter.SignalAndWait(TestTimeout));
                        return trackerB.PauseWhileWaiting(() =>
                            coordinator.RunConcurrentJob(new TestJobC(1), () =>
                                trackerC.Track(() =>
                                {
                                    Thread.Sleep(10);

                                    return 2;
                                })));
                    }));
            },
            out _,
            out var t2);

        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobC(1), () =>
                    trackerC.Track(() =>
                    {
                        Assert.IsTrue(allHoldingOuter.SignalAndWait(TestTimeout));
                        return trackerC.PauseWhileWaiting(() =>
                            coordinator.RunConcurrentJob(new TestJobA(1), () =>
                                trackerA.Track(() =>
                                {
                                    Thread.Sleep(10);

                                    return 3;
                                })));
                    }));
            },
            out _,
            out var t3);

        Assert.IsTrue(Task.WaitAll([t1, t2, t3], TestTimeout), "Three-long-job-cycle deadlocked!");
        Assert.AreEqual(1, trackerA.Peak);
        Assert.AreEqual(1, trackerB.Peak);
        Assert.AreEqual(1, trackerC.Peak);
    }

    [Test]
    public void RunConcurrentJob_LimitTwoPoolWithOneRunningHolder_WaitsForRunningHolderInsteadOfBreakingDeadlock()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var holderTracker = new ConcurrencyTracker();

        using var xClaimed = new ManualResetEventSlim(false);
        using var t1InPool = new ManualResetEventSlim(false);
        using var t1ApproachingX = new ManualResetEventSlim(false);
        using var t2InPool = new ManualResetEventSlim(false);
        using var releaseT2 = new ManualResetEventSlim(false);
        using var t3ApproachingPool = new ManualResetEventSlim(false);

        var t3EnteredPool = 0;
        Thread? t1Thread = null;
        Thread? t3Thread = null;

        // T3 owns single-flight "Content/x.xnb".
        StartDedicatedThread(() =>
            {
                coordinator.RunSingleFlight(
                    "x.txt",
                    "Content/x.xnb",
                    buildHash: 1,
                    executeBuild: () =>
                    {
                        xClaimed.Set();

                        Assert.IsTrue(t1ApproachingX.Wait(TestTimeout));
                        Assert.IsTrue(t2InPool.Wait(TestTimeout));

                        WaitForThreadBlocked(t1Thread!);

                        t3ApproachingPool.Set();
                        coordinator.RunConcurrentJob(new TestJobA(2), () =>
                            holderTracker.Track(() =>
                            {
                                Interlocked.Exchange(ref t3EnteredPool, 1);

                                return 0;
                            }));

                        return null;
                    },
                    onSharedResult: _ => { });
            },
            out t3Thread,
            out var t3Task);

        Assert.IsTrue(xClaimed.Wait(TestTimeout));

        // T1 acquires slot 1 of TestJobA(2) and blocks waiting on "Content/x.xnb".
        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobA(2), () =>
                    holderTracker.Track(() =>
                    {
                        t1InPool.Set();
                        t1ApproachingX.Set();
                        coordinator.RunSingleFlight(
                            "x.txt",
                            "Content/x.xnb",
                            buildHash: 1,
                            executeBuild: () => null,
                            onSharedResult: _ => { });

                        return 0;
                    }));
            },
            out t1Thread,
            out var t1Task);

        Assert.IsTrue(t1InPool.Wait(TestTimeout));

        // T2 acquires slot 2 of TestJobA(2) and stays actively running (Executing == 1).
        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobA(2), () =>
                    holderTracker.Track(() =>
                    {
                        t2InPool.Set();
                        Assert.IsTrue(releaseT2.Wait(TestTimeout));

                        return 0;
                    }));
            },
            out _,
            out var t2Task);

        Assert.IsTrue(t3ApproachingPool.Wait(TestTimeout));

        WaitForThreadBlocked(t3Thread);

        // Because T2 is actively running, CanBreakDeadlock must NOT admit T3 as a 3rd holder.
        Assert.AreEqual(0, Volatile.Read(ref t3EnteredPool));
        Assert.AreEqual(2, holderTracker.Peak);

        releaseT2.Set();

        Assert.IsTrue(Task.WaitAll([t1Task, t2Task, t3Task], TestTimeout));
        Assert.AreEqual(1, Volatile.Read(ref t3EnteredPool));
        Assert.AreEqual(2, holderTracker.Peak);
    }

    [Test]
    public void RunSingleFlight_WaiterHoldingLimitedPool_DoesNotResumeUntilAsyncBorrowerExitsPool()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var activeInPoolA = new ConcurrencyTracker();

        using var xStarted = new ManualResetEventSlim(false);
        using var t1ApproachingX = new ManualResetEventSlim(false);
        using var t3EnteredPoolA = new ManualResetEventSlim(false);
        using var releaseT3FromPoolA = new ManualResetEventSlim(false);

        Thread? t1Thread = null;
        Task? t3Task = null;
        var t1OnSharedCalled = 0;

        // T2 owns "Content/x.xnb", launches async child T3 that borrows TestJobA(1),
        // and finishes "Content/x.xnb" while T3 is still actively executing inside TestJobA(1).
        StartDedicatedThread(() =>
            {
                coordinator.RunSingleFlight(
                    "x.txt",
                    "Content/x.xnb",
                    buildHash: 1,
                    executeBuild: () =>
                    {
                        xStarted.Set();
                        Assert.IsTrue(t1ApproachingX.Wait(TestTimeout));
                        WaitForThreadBlocked(t1Thread!);

                        StartDedicatedThread(() =>
                            {
                                coordinator.RunConcurrentJob(new TestJobA(1), () =>
                                    activeInPoolA.Track(() =>
                                    {
                                        t3EnteredPoolA.Set();
                                        Assert.IsTrue(releaseT3FromPoolA.Wait(TestTimeout));

                                        return 0;
                                    }));
                            },
                            out _,
                            out t3Task);

                        Assert.IsTrue(t3EnteredPoolA.Wait(TestTimeout));

                        return new StubFileCache("x-cache");
                    },
                    onSharedResult: _ => { });
            },
            out _,
            out var t2Task);

        Assert.IsTrue(xStarted.Wait(TestTimeout));

        // T1 holds TestJobA(1) and blocks waiting on "content/x.xnb".
        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobA(1), () =>
                    activeInPoolA.Track(() =>
                    {
                        t1ApproachingX.Set();
                        return activeInPoolA.PauseWhileWaiting(() =>
                        {
                            coordinator.RunSingleFlight(
                                "x.txt",
                                "Content/x.xnb",
                                buildHash: 1,
                                executeBuild: () => null,
                                onSharedResult: _ => Interlocked.Exchange(ref t1OnSharedCalled, 1));

                            return 0;
                        });
                    }));
            },
            out t1Thread,
            out var t1Task);

        // Wait until T2 has completely finished "Content/x.xnb" (Completion.SetResult already fired).
        Assert.IsTrue(t2Task.Wait(TestTimeout));

        // Give T1's continuation time to run into RunSingleFlight's finally CanResumeHeldPools gate.
        Thread.Sleep(25);

        WaitForThreadBlocked(t1Thread);

        // T1 must remain suspended at the CanResumeHeldPools gate while T3 is still in TestJobA(1).
        Assert.AreEqual(0, Volatile.Read(ref t1OnSharedCalled));
        Assert.AreEqual(1, activeInPoolA.Peak);

        releaseT3FromPoolA.Set();

        Assert.IsTrue(Task.WaitAll([t1Task, t3Task!], TestTimeout));
        Assert.AreEqual(1, Volatile.Read(ref t1OnSharedCalled));
        Assert.AreEqual(1, activeInPoolA.Peak);
    }

    [Test]
    public void RunConcurrentJob_WaiterHoldingPool_DoesNotResumeWhenTargetPoolOpensUntilBorrowerExitsHeldPool()
    {
        var coordinator = new ContentBuildCoordinator(StringComparer.Ordinal);
        var activeInPoolA = new ConcurrencyTracker();

        using var yStarted = new ManualResetEventSlim(false);
        using var t2EnteredB = new ManualResetEventSlim(false);
        using var t3ApproachingY = new ManualResetEventSlim(false);
        using var t1ApproachingB = new ManualResetEventSlim(false);
        using var t2EnteredA = new ManualResetEventSlim(false);
        using var releaseT2FromA = new ManualResetEventSlim(false);

        Thread? t1Thread = null;
        Thread? t3Thread = null;
        Task? t2Task = null;
        var t1EnteredB = 0;

        // T4 owns "Content/y.xnb", spawns T2 (inheriting ActiveBuilds = { "Content/y.xnb" }),
        // and finishes "Content/y.xnb" once T2 has borrowed TestJobA(1), freeing T3 from TestJobB(2).
        StartDedicatedThread(() =>
            {
                coordinator.RunSingleFlight(
                    "y.txt",
                    "Content/y.xnb",
                    buildHash: 1,
                    executeBuild: () =>
                    {
                        yStarted.Set();

                        StartDedicatedThread(() =>
                            {
                                coordinator.RunConcurrentJob(new TestJobB(2), () =>
                                {
                                    t2EnteredB.Set();

                                    Assert.IsTrue(t3ApproachingY.Wait(TestTimeout));
                                    Assert.IsTrue(t1ApproachingB.Wait(TestTimeout));

                                    WaitForThreadBlocked(t3Thread!);
                                    WaitForThreadBlocked(t1Thread!);

                                    coordinator.RunConcurrentJob(new TestJobA(1), () =>
                                        activeInPoolA.Track(() =>
                                        {
                                            t2EnteredA.Set();

                                            Assert.IsTrue(releaseT2FromA.Wait(TestTimeout));

                                            return 0;
                                        }));

                                    return 0;
                                });
                            },
                            out _,
                            out t2Task);

                        Assert.IsTrue(t2EnteredA.Wait(TestTimeout));

                        return null;
                    },
                    onSharedResult: _ => { });
            },
            out _,
            out var t4Task);

        Assert.IsTrue(yStarted.Wait(TestTimeout));
        Assert.IsTrue(t2EnteredB.Wait(TestTimeout));

        // T3 takes the second slot of TestJobB(2) and blocks on "Content/y.xnb".
        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobB(2), () =>
                {
                    t3ApproachingY.Set();
                    coordinator.RunSingleFlight(
                        "y.txt",
                        "Content/y.xnb",
                        buildHash: 1,
                        executeBuild: () => null,
                        onSharedResult: _ => { });

                    return 0;
                });
            },
            out t3Thread,
            out var t3Task);

        Assert.IsTrue(t3ApproachingY.Wait(TestTimeout));
        WaitForThreadBlocked(t3Thread);

        // T1 holds TestJobA(1) and blocks waiting for full TestJobB(2).
        StartDedicatedThread(() =>
            {
                coordinator.RunConcurrentJob(new TestJobA(1), () =>
                    activeInPoolA.Track(() =>
                    {
                        t1ApproachingB.Set();

                        return activeInPoolA.PauseWhileWaiting(() =>
                            coordinator.RunConcurrentJob(new TestJobB(2), () =>
                            {
                                Interlocked.Exchange(ref t1EnteredB, 1);

                                return 0;
                            }));
                    }));
            },
            out t1Thread,
            out var t1Task);

        // Wait for T4 ("Content/y.xnb") and T3 to finish completely, freeing a slot in TestJobB(2)
        // and pulsing _coordinatorLock while T2 is STILL executing inside TestJobA(1).
        Assert.IsTrue(Task.WaitAll([t4Task, t3Task], TestTimeout));

        Thread.Sleep(25);

        WaitForThreadBlocked(t1Thread);

        // Even though TestJobB(2) now has capacity (1/2), T1 must NOT resume while T2 executes in TestJobA(1).
        Assert.AreEqual(0, Volatile.Read(ref t1EnteredB));
        Assert.AreEqual(1, activeInPoolA.Peak);

        releaseT2FromA.Set();

        Assert.IsTrue(Task.WaitAll([t1Task, t2Task!], TestTimeout));
        Assert.AreEqual(1, Volatile.Read(ref t1EnteredB));
        Assert.AreEqual(1, activeInPoolA.Peak);
    }
}
