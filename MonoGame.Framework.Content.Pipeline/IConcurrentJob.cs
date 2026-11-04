// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using MonoGame.Framework.Content.Pipeline.Builder;

namespace Microsoft.Xna.Framework.Content.Pipeline;

/// <summary>
/// Defines concurrency limits for a content pipeline importer or processor type.
/// </summary>
public interface IConcurrentJob
{
    /// <summary>
    /// The number of concurrent instances of this processor is limited to this value.
    /// </summary>
    /// <remarks>
    /// <para>
    /// If set at 0, concurrency is unlimited.
    /// Regardless of this value, the concurrency is bounded by <see cref="ContentBuilderParams.MaxDegreeOfParallelism"/>.
    /// </para>
    /// <para>
    /// When designing an importer or processor, it is important to consider the possibility of concurrent execution of multiple instances.
    /// This design consideration includes any external resources it uses.
    /// The simplest way of ensuring this is to build it stateless.
    /// The amount of resources consumed during processing should also be considered as part of the decision about the concurrency limit.
    /// </para>
    /// <para>
    /// One concurrency pool is shared per concrete importer or processor <see cref="System.Type"/>, with the strictest non-zero limit among running instances taking effect.
    /// Nested and fanned-out work started by a job runs on that job's slot.
    /// On <see cref="ContentImporter{T}"/> and <see cref="ContentProcessor{TInput, TOutput}"/>, this property includes a setter so consumers can configure the limit per instance, while authors of non-concurrency-safe types can override only the getter to lock the limit.
    /// Subclasses of built-in importers and processors inherit <c>0</c>; override this property if a subclass introduces state that is not concurrency-safe.
    /// </para>
    /// </remarks>
    ushort ConcurrencyLimit => 1;
}
