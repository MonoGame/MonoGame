using System.Diagnostics;
using System.Runtime.InteropServices;

namespace MonoGame.Framework.Content.Pipeline.Builder;

/// <summary>
/// Flushes the content cache when the build is cut short by CTRL+C, CTRL+Break, terminal shutdown
/// or a similar termination request, so that the content that was processed so far isn't rebuilt next time.
/// Hard kills such as SIGKILL can't be intercepted.
/// </summary>
internal sealed class InterruptCacheFlusher : IDisposable
{
    private static readonly PosixSignal[] Signals =
    [
        PosixSignal.SIGINT,
        PosixSignal.SIGQUIT,
        PosixSignal.SIGHUP,
        PosixSignal.SIGTERM,
    ];

    private readonly List<PosixSignalRegistration> _registrations = [];

    public InterruptCacheFlusher(ContentBuilder builder)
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
