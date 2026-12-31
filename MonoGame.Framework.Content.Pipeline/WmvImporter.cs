// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

namespace Microsoft.Xna.Framework.Content.Pipeline
{
    /// <summary>
    /// Provides methods for reading Windows Media Video (.wmv) files for use in the Content Pipeline.
    /// </summary>
    [ContentImporter(".wmv", DisplayName = "Wmv Importer - MonoGame", DefaultProcessor = "VideoProcessor")]
    public class WmvImporter : ContentImporter<VideoContent>
    {
        /// <summary>
        /// Initializes a new instance of <see cref="WmvImporter"/>.
        /// </summary>
        public WmvImporter()
        {
            if (GetType() == typeof(WmvImporter))
            {
                ConcurrencyLimit = 0;
            }
        }

        /// <summary>
        /// Called by the XNA Framework when importing a .wmv file to be used as a game asset. This is the method called by the XNA Framework when an asset is to be imported into an object that can be recognized by the Content Pipeline.
        /// </summary>
        /// <param name="filename">Name of a game asset file.</param>
        /// <param name="context">Contains information for importing a game asset, such as a logger interface.</param>
        /// <returns>Resulting game asset.</returns>
        public override VideoContent Import(string filename, ContentImporterContext context) => new(filename);
    }
}
