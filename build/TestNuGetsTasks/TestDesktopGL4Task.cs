
namespace BuildScripts;

[TaskName("TestDesktopGL4")]
public sealed class TestDesktopGL4Task : TestMonoGameTemplateTaskBase
{
    private static readonly PlatformFamily[] _supportedPlatforms = { PlatformFamily.Windows, PlatformFamily.Linux, PlatformFamily.OSX };
    
    protected override string TemplateName => "DesktopGL4";
    protected override string ProjectFolderName => "desktopgl4";
    protected override string TemplateShortName => "mgdesktopgl4";
    protected override PlatformFamily[] SupportedPlatforms => _supportedPlatforms;
}
