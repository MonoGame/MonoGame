// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

using Microsoft.Xna.Framework.Content.Pipeline.Graphics;

namespace Microsoft.Xna.Framework.Content.Pipeline
{
    /// <summary>
    /// Provides methods for reading effect (.fx) files for use in the Content Pipeline.
    /// </summary>
    [ContentImporter(".fx", DisplayName = "Effect Importer - MonoGame", DefaultProcessor = "EffectProcessor")]
    public class EffectImporter : ContentImporter<EffectContent>
    {
        /// <summary>
        /// Initializes a new instance of <see cref="EffectImporter"/>.
        /// </summary>
        public EffectImporter()
        {
            if (GetType() == typeof(EffectImporter))
            {
                ConcurrencyLimit = 0;
            }
        }

        /// <summary>
        /// Called by the XNA Framework when importing an .fx file to be used as a game asset. This is the method called by the XNA Framework when an asset is to be imported into an object that can be recognized by the Content Pipeline.
        /// </summary>
        /// <param name="filename">Name of a game asset file.</param>
        /// <param name="context">Contains information for importing a game asset, such as a logger interface.</param>
        /// <returns>Resulting game asset.</returns>
        public override EffectContent Import(string filename, ContentImporterContext context)
        {
            using var reader = new StreamReader(filename);
            return new EffectContent
            {
                Identity = new ContentIdentity(filename),
                EffectCode = reader.ReadToEnd()
            };
        }
    }
}
