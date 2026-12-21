// MonoGame - Copyright (C) MonoGame Foundation, Inc
// This file is subject to the terms and conditions defined in
// file 'LICENSE.txt', which is part of this source code package.

#if DESKTOPGL

using System;
using System.IO;
using System.Linq;
using System.Text;
using Microsoft.Xna.Framework.Graphics;
using NUnit.Framework;

namespace MonoGame.Tests.Graphics
{
    [TestFixture]
    internal class ShaderEs3Test
    {
        private static readonly string[] EffectsList =
        {
            "AlphaTestEffect",
            "BasicEffect",
            "DualTextureEffect",
            "EnvironmentMapEffect",
            "SkinnedEffect",
            "SpriteEffect",
        };

        private static string[] ReadGlslFromManifestStream(string effectName)
        {
            var assembly = typeof(Shader).Assembly;
            var resource = $"Microsoft.Xna.Framework.Platform.Graphics.Effect.Resources.{effectName}.ogl.mgfxo";

            using var stream = assembly.GetManifestResourceStream(resource);
            Assert.That(stream, Is.Not.Null, resource);

            using var memory = new MemoryStream();
            stream.CopyTo(memory);
            var data = memory.ToArray();
            var marker = Encoding.ASCII.GetBytes("#ifdef GL_ES");

            var blobs = new System.Collections.Generic.List<string>();
            for (var i = 4; i <= data.Length - marker.Length; i++)
            {
                if (!data.AsSpan(i, marker.Length).SequenceEqual(marker))
                    continue;

                var length = BitConverter.ToInt32(data, i - 4);
                blobs.Add(Encoding.ASCII.GetString(data, i, length));
                i += length - 1;
            }

            return blobs.ToArray();
        }

        [Test]
        [TestCaseSource(nameof(EffectsList))]
        public void UpgradeBuiltInShadersToEs3Layout(string effectName)
        {
            var effectStrem = ReadGlslFromManifestStream(effectName);
            Assert.That(effectStrem, Is.Not.Empty);

            foreach (var glsl in effectStrem)
            {
                var stage = glsl.Contains("precision mediump float;", StringComparison.Ordinal)
                    ? ShaderStage.Pixel
                    : ShaderStage.Vertex;

                var upgraded = Shader.UpgradeEs2ShaderSourceToEs3(glsl, stage);

                Assert.That(upgraded, Does.StartWith("#version 300 es"));

                if (stage != ShaderStage.Pixel)
                    continue;

                const string decl = "out mediump vec4 _mgColor0;";
                var declIndex = upgraded.IndexOf(decl, StringComparison.Ordinal);
                Assert.That(declIndex, Is.GreaterThan(0), "Missing colour output declaration.");
                Assert.That(upgraded.IndexOf(decl, declIndex + 1, StringComparison.Ordinal), Is.EqualTo(-1));
                Assert.That(declIndex, Is.LessThan(upgraded.IndexOf("void main", StringComparison.Ordinal)));
                Assert.That(upgraded, Does.Not.Contain("gl_FragColor"));
            }
        }

        [Test]
        public void HandleCrLfAndLf()
        {
            const string source =
                "#ifdef GL_ES\nprecision mediump float;\n#endif\n" +
                "#define ps_oC0 gl_FragColor\nvoid main()\n{\n  ps_oC0 = vec4(1.0);\n}\n";

            foreach (var text in new[] { source, source.Replace("\n", "\r\n") })
            {
                var upgraded = Shader.UpgradeEs2ShaderSourceToEs3(text, ShaderStage.Pixel);
                Assert.That(upgraded, Does.StartWith("#version 300 es"));
                Assert.That(upgraded.IndexOf("out mediump vec4 _mgColor0;", StringComparison.Ordinal),
                    Is.InRange(1, upgraded.IndexOf("void main", StringComparison.Ordinal)));
            }
        }
    }
}

#endif
