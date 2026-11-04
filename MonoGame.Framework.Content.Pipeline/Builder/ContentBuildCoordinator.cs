// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using System.Collections.Immutable;
using System.Diagnostics;
using Microsoft.Xna.Framework.Content.Pipeline;

namespace MonoGame.Framework.Content.Pipeline.Builder;

/// <summary>
/// Coordinates parallel batch execution, single-flight output deduplication,
/// circular content dependency detection, and <see cref="IConcurrentJob"/> pool throttling.
/// </summary>
internal sealed class ContentBuildCoordinator
{
    internal readonly record struct BuildResult(
        string RelativeSourcePath,
        int BuildHash,
        IContentFileCache? FileCache,
        bool Failed);

    private sealed class InFlightBuild
    {
        public required int OwnerThreadId { get; init; }

        public TaskCompletionSource<BuildResult> Completion { get; } =
            new(TaskCreationOptions.RunContinuationsAsynchronously);
    }

    private sealed class ConcurrencyPool(Type type)
    {
        public Type Type { get; } = type;
        public readonly List<PoolHolder> Holders = [];
    }

    private sealed class PoolHolder(ConcurrencyPool pool, int threadId, ushort limit)
    {
        public ConcurrencyPool Pool { get; } = pool;
        public int ThreadId { get; } = threadId;
        public ushort Limit { get; } = limit;
        public volatile bool Released;
    }

    private readonly record struct BlockedWait(
        ImmutableHashSet<PoolHolder> Held,
        ImmutableHashSet<string> ActiveBuilds,
        ConcurrencyPool? Pool,
        ushort IncomingLimit,
        string? WaitedPath);

    private static readonly ImmutableHashSet<PoolHolder> NoHolders = [];

    private readonly StringComparer _pathComparer;
    private readonly ImmutableHashSet<string> _emptyBuildStack;
    private readonly object _coordinatorLock = new();
    private readonly Dictionary<string, InFlightBuild> _inFlightByPath;
    private readonly AsyncLocal<ImmutableHashSet<string>> _activeBuildStack = new();
    private readonly Dictionary<Type, ConcurrencyPool> _pools = [];
    private readonly Dictionary<int, BlockedWait> _blockedThreads = [];
    private readonly AsyncLocal<ImmutableHashSet<PoolHolder>> _heldHolders = new();

    /// <summary>
    /// Contains the build results in the current batch.
    /// Remains <see langword="null"/> outside batch runs (e.g., server mode).
    /// </summary>
    private Dictionary<string, BuildResult>? _batchResultsInCurrentRun;

    public ContentBuildCoordinator(StringComparer pathComparer)
    {
        _pathComparer = pathComparer;
        _emptyBuildStack = ImmutableHashSet<string>.Empty.WithComparer(pathComparer);
        _inFlightByPath = new Dictionary<string, InFlightBuild>(pathComparer);
    }

    public void RunBatch<TItem>(IReadOnlyCollection<TItem> items, int maxDegreeOfParallelism, Action<TItem> body)
    {
        _batchResultsInCurrentRun = new Dictionary<string, BuildResult>(_pathComparer);

        var parallelOptions = new ParallelOptions
        {
            MaxDegreeOfParallelism = maxDegreeOfParallelism,
        };

        try
        {
            Parallel.ForEach(items, parallelOptions, body);
        }
        finally
        {
            _batchResultsInCurrentRun = null;
        }
    }

    public TResult RunConcurrentJob<TResult>(IConcurrentJob job, Func<TResult> action)
    {
        var limit = job.ConcurrencyLimit;
        if (limit == 0)
        {
            return action();
        }

        var jobType = job.GetType();
        var held = _heldHolders.Value ?? NoHolders;
        if (FlowHoldsType(held, jobType))
        {
            return action();
        }

        var threadId = Environment.CurrentManagedThreadId;
        PoolHolder holder;
        lock (_coordinatorLock)
        {
            if (!_pools.TryGetValue(jobType, out var pool))
            {
                pool = new ConcurrencyPool(jobType);
                _pools[jobType] = pool;
            }

            if (!CanEnter(pool, limit))
            {
                _blockedThreads[threadId] = new BlockedWait(held, _activeBuildStack.Value ?? _emptyBuildStack, pool, limit, null);
                Monitor.PulseAll(_coordinatorLock);
                try
                {
                    while ((!CanEnter(pool, limit) && !CanBreakDeadlock(pool, threadId))
                        || !CanResumeHeldPools(held))
                    {
                        Monitor.Wait(_coordinatorLock);
                    }
                }
                finally
                {
                    _blockedThreads.Remove(threadId);
                }
            }

            holder = new PoolHolder(pool, threadId, limit);
            pool.Holders.Add(holder);
        }

        _heldHolders.Value = held.Add(holder);
        try
        {
            return action();
        }
        finally
        {
            _heldHolders.Value = held;
            lock (_coordinatorLock)
            {
                holder.Released = true;
                holder.Pool.Holders.Remove(holder);
                Monitor.PulseAll(_coordinatorLock);
            }
        }
    }

    public TResult RunInMemoryBuild<TResult>(string relativeDstPath, string buildStackKey, Func<TResult> executeBuild)
    {
        var previousBuildStack = _activeBuildStack.Value ?? _emptyBuildStack;
        if (previousBuildStack.Contains(relativeDstPath) || previousBuildStack.Contains(buildStackKey))
        {
            throw new PipelineException($"Circular content dependency detected while building '{relativeDstPath}'.");
        }

        _activeBuildStack.Value = previousBuildStack.Add(buildStackKey);
        try
        {
            return executeBuild();
        }
        finally
        {
            _activeBuildStack.Value = previousBuildStack;
        }
    }

    public void RunSingleFlight(
        string relativeSrcPath,
        string relativeDstPath,
        int buildHash,
        Func<IContentFileCache?> executeBuild,
        Action<BuildResult> onSharedResult)
    {
        var previousBuildStack = _activeBuildStack.Value ?? _emptyBuildStack;
        if (previousBuildStack.Contains(relativeDstPath))
        {
            throw new PipelineException($"Circular content dependency detected while building '{relativeDstPath}'.");
        }

        var currentThreadId = Environment.CurrentManagedThreadId;
        var held = _heldHolders.Value ?? NoHolders;
        InFlightBuild? ownedBuild = null;
        InFlightBuild? existingEntry = null;
        BuildResult? cachedBatchResult = null;

        lock (_coordinatorLock)
        {
            if (_batchResultsInCurrentRun != null
                && _batchResultsInCurrentRun.TryGetValue(relativeDstPath, out var completedBatchResult))
            {
                cachedBatchResult = completedBatchResult;
            }
            else if (_inFlightByPath.TryGetValue(relativeDstPath, out existingEntry))
            {
                if (IsCircularWait(currentThreadId, relativeDstPath, previousBuildStack))
                {
                    throw new PipelineException($"Circular content dependency detected while building '{relativeDstPath}'!");
                }

                _blockedThreads[currentThreadId] = new BlockedWait(held, previousBuildStack, null, 0, relativeDstPath);
                Monitor.PulseAll(_coordinatorLock);
            }
            else
            {
                ownedBuild = new InFlightBuild
                {
                    OwnerThreadId = currentThreadId,
                };

                _inFlightByPath[relativeDstPath] = ownedBuild;
            }
        }

        if (cachedBatchResult is { } batchResult)
        {
            onSharedResult(batchResult);
            return;
        }

        if (existingEntry != null)
        {
            BuildResult sharedResult;
            var waitCompleted = false;
            try
            {
                sharedResult = existingEntry
                    .Completion
                    .Task
                    .GetAwaiter()
                    .GetResult();
                waitCompleted = true;
            }
            finally
            {
                lock (_coordinatorLock)
                {
                    try
                    {
                        if (waitCompleted && !held.IsEmpty && !CanResumeHeldPools(held))
                        {
                            _blockedThreads[currentThreadId] = new BlockedWait(held, previousBuildStack, null, 0, null);
                            while (!CanResumeHeldPools(held))
                            {
                                Monitor.Wait(_coordinatorLock);
                            }
                        }
                    }
                    finally
                    {
                        _blockedThreads.Remove(currentThreadId);
                    }
                }
            }

            onSharedResult(sharedResult);
            return;
        }

        Debug.Assert(ownedBuild != null);

        IContentFileCache? producedFileCache = null;
        var failed = true;
        _activeBuildStack.Value = previousBuildStack.Add(relativeDstPath);
        try
        {
            producedFileCache = executeBuild();
            failed = false;
        }
        finally
        {
            _activeBuildStack.Value = previousBuildStack;
            var finalResult = new BuildResult(relativeSrcPath, buildHash, producedFileCache, failed);
            lock (_coordinatorLock)
            {
                if (_batchResultsInCurrentRun != null)
                {
                    _batchResultsInCurrentRun[relativeDstPath] = finalResult;
                }

                _inFlightByPath.Remove(relativeDstPath);
            }

            ownedBuild.Completion.SetResult(finalResult);
        }
    }

    private static bool FlowHoldsType(ImmutableHashSet<PoolHolder> held, Type type)
    {
        foreach (var holder in held)
        {
            if (!holder.Released && holder.Pool.Type == type)
            {
                return true;
            }
        }

        return false;
    }

    private static int EffectiveLimit(ConcurrencyPool pool)
    {
        var min = int.MaxValue;
        foreach (var holder in pool.Holders)
        {
            if (holder.Limit < min)
            {
                min = holder.Limit;
            }
        }

        return min;
    }

    private static int MinLimit(ConcurrencyPool pool, ushort incomingLimit)
    {
        var poolMin = EffectiveLimit(pool);
        return incomingLimit < poolMin ? incomingLimit : poolMin;
    }

    private static bool CanEnter(ConcurrencyPool pool, ushort incomingLimit)
    {
        return pool.Holders.Count < MinLimit(pool, incomingLimit);
    }

    private bool IsBlocked(PoolHolder holder)
    {
        if (_blockedThreads.ContainsKey(holder.ThreadId))
        {
            return true;
        }

        foreach (var (_, wait) in _blockedThreads)
        {
            if (wait.Held.Contains(holder))
            {
                return true;
            }
        }

        return false;
    }

    private int Executing(ConcurrencyPool pool)
    {
        var count = 0;
        foreach (var holder in pool.Holders)
        {
            if (!IsBlocked(holder))
            {
                count++;
            }
        }

        return count;
    }

    private bool CanResumeHeldPools(ImmutableHashSet<PoolHolder> held)
    {
        foreach (var holder in held)
        {
            if (!holder.Released && Executing(holder.Pool) >= EffectiveLimit(holder.Pool))
            {
                return false;
            }
        }

        return true;
    }

    private bool CanBreakDeadlock(ConcurrencyPool pool, int threadId)
    {
        return Executing(pool) == 0 && WouldDeadlock(threadId, pool);
    }

    private bool IsThreadStuck(int threadId, HashSet<int> canFinish)
    {
        return _blockedThreads.ContainsKey(threadId) && !canFinish.Contains(threadId);
    }

    private bool IsHolderStuck(PoolHolder holder, HashSet<int> canFinish)
    {
        if (IsThreadStuck(holder.ThreadId, canFinish))
        {
            return true;
        }

        foreach (var (blockedThreadId, wait) in _blockedThreads)
        {
            if (!canFinish.Contains(blockedThreadId) && wait.Held.Contains(holder))
            {
                return true;
            }
        }

        return false;
    }

    private bool IsBuildStuck(string path, HashSet<int> canFinish)
    {
        if (!_inFlightByPath.TryGetValue(path, out var inFlight))
        {
            return false;
        }

        if (IsThreadStuck(inFlight.OwnerThreadId, canFinish))
        {
            return true;
        }

        foreach (var (blockedThreadId, wait) in _blockedThreads)
        {
            if (!canFinish.Contains(blockedThreadId) && wait.ActiveBuilds.Contains(path))
            {
                return true;
            }
        }

        return false;
    }

    private bool CanPoolOpenFor(ConcurrencyPool pool, ushort incomingLimit, HashSet<int> canFinish)
    {
        var stuckCount = 0;
        int minLimit = incomingLimit;
        foreach (var holder in pool.Holders)
        {
            if (IsHolderStuck(holder, canFinish))
            {
                stuckCount++;
                if (holder.Limit < minLimit)
                {
                    minLimit = holder.Limit;
                }
            }
        }

        return stuckCount < minLimit;
    }

    private HashSet<int> ComputeCanFinish()
    {
        var canFinish = new HashSet<int>();
        bool changed;
        do
        {
            changed = false;
            foreach (var (threadId, wait) in _blockedThreads)
            {
                if (canFinish.Contains(threadId))
                {
                    continue;
                }

                var resolved = wait.WaitedPath is { } path
                    ? !IsBuildStuck(path, canFinish)
                    : wait.Pool is { } pool
                        ? CanPoolOpenFor(pool, wait.IncomingLimit, canFinish)
                        : true;

                if (resolved)
                {
                    canFinish.Add(threadId);
                    changed = true;
                }
            }
        }
        while (changed);

        return canFinish;
    }

    private bool WouldDeadlock(int startThreadId, ConcurrencyPool targetPool)
    {
        var canFinish = ComputeCanFinish();
        if (canFinish.Contains(startThreadId))
        {
            return false;
        }

        var visited = new HashSet<int>();
        var stack = new Stack<int>();

        EnqueuePoolHolderThreads(targetPool, canFinish, visited, stack);

        while (stack.Count > 0)
        {
            var current = stack.Pop();
            if (current == startThreadId)
            {
                return true;
            }

            if (!_blockedThreads.TryGetValue(current, out var blockedWait))
            {
                continue;
            }

            if (blockedWait.WaitedPath is { } waitedPath)
            {
                PushBuildHolders(waitedPath, canFinish, visited, stack);
            }
            else if (blockedWait.Pool is { } waitedPool)
            {
                EnqueuePoolHolderThreads(waitedPool, canFinish, visited, stack);
            }
        }

        return false;
    }

    private void EnqueuePoolHolderThreads(ConcurrencyPool pool, HashSet<int> skipSet, HashSet<int> visited, Stack<int> stack)
    {
        foreach (var holder in pool.Holders)
        {
            if (!skipSet.Contains(holder.ThreadId) && visited.Add(holder.ThreadId))
            {
                stack.Push(holder.ThreadId);
            }

            foreach (var (blockedThreadId, wait) in _blockedThreads)
            {
                if (wait.Held.Contains(holder)
                    && !skipSet.Contains(blockedThreadId)
                    && visited.Add(blockedThreadId))
                {
                    stack.Push(blockedThreadId);
                }
            }
        }
    }

    private void PushBuildHolders(string path, HashSet<int>? skipSet, HashSet<int> visited, Stack<int> stack)
    {
        if (!_inFlightByPath.TryGetValue(path, out var inFlight))
        {
            return;
        }

        if ((skipSet == null || !skipSet.Contains(inFlight.OwnerThreadId))
            && visited.Add(inFlight.OwnerThreadId))
        {
            stack.Push(inFlight.OwnerThreadId);
        }

        foreach (var (blockedThreadId, wait) in _blockedThreads)
        {
            if (wait.ActiveBuilds.Contains(path)
                && (skipSet == null || !skipSet.Contains(blockedThreadId))
                && visited.Add(blockedThreadId))
            {
                stack.Push(blockedThreadId);
            }
        }
    }

    private bool IsCircularWait(int currentThreadId, string targetPath, ImmutableHashSet<string> activeBuildStack)
    {
        var visited = new HashSet<int>();
        var stack = new Stack<int>();

        PushBuildHolders(targetPath, skipSet: null, visited, stack);

        while (stack.Count > 0)
        {
            var threadId = stack.Pop();
            if (threadId == currentThreadId)
            {
                return true;
            }

            if (_blockedThreads.TryGetValue(threadId, out var wait)
                && wait.WaitedPath is { } waitedPath)
            {
                if (activeBuildStack.Contains(waitedPath))
                {
                    Debug.WriteLine($"Circular dependency detected! Current Thread: {currentThreadId}, In-flight Thread: {threadId}, Waited Path: {waitedPath}");
                    return true;
                }

                PushBuildHolders(waitedPath, skipSet: null, visited, stack);
            }
        }

        return false;
    }
}
