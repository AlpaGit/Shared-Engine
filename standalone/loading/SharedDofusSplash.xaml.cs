using System;
using System.ComponentModel;
using System.IO;
using System.IO.MemoryMappedFiles;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace SharedEngine.Loading;

internal sealed partial class SharedDofusSplash : Window
{
    private const int ExtendedStyle = -20;
    private const int ToolWindow = 0x80;
    private const int TransparentToInput = 0x20;
    private const int AppWindow = 0x40000;
    private const int NoActivate = 0x08000000;
    private static readonly TimeSpan StartupLimit = TimeSpan.FromMinutes(3);

    private enum StartupState
    {
        Starting,
        EngineReady,
        ViewCreated,
        ViewVisible,
        Cancelled,
    }

    private readonly Process _launcher;
    private readonly MemoryMappedViewAccessor _status;
    private readonly Stopwatch _elapsed = Stopwatch.StartNew();
    private readonly DispatcherTimer _timer;
    private int _stage;
    private double _stageEnteredSec;
    private double _lastProbeSec = -1;
    private bool _closing;

    private SharedDofusSplash(string executable, Process launcher, MemoryMappedViewAccessor status)
    {
        InitializeComponent();
        _launcher = launcher;
        _status = status;
        Logo.Source = ReadIcon(executable);
        if (Logo.Source is null) Logo.Visibility = Visibility.Collapsed;

        _timer = new DispatcherTimer(DispatcherPriority.Render, Dispatcher)
        {
            Interval = TimeSpan.FromMilliseconds(33)
        };
        _timer.Tick += (_, _) => UpdateStartup();
    }

    [STAThread]
    private static int Main(string[] args)
    {
        if (args.Length != 3 || !int.TryParse(args[1], out int pid) || pid <= 0) return 1;
        try
        {
            using var launcher = Process.GetProcessById(pid);
            using var mapping = MemoryMappedFile.OpenExisting(args[2], MemoryMappedFileRights.Read);
            using var status = mapping.CreateViewAccessor(0, sizeof(int), MemoryMappedFileAccess.Read);
            if (launcher.HasExited || (StartupState)status.ReadInt32(0) >= StartupState.ViewVisible) return 0;
            var application = new Application { ShutdownMode = ShutdownMode.OnMainWindowClose };
            var splash = new SharedDofusSplash(args[0], launcher, status);
            splash._timer.Start();
            return application.Run(splash);
        }
        catch (Exception ex) when (ex is InvalidOperationException or ArgumentException or Win32Exception
            or IOException or UnauthorizedAccessException or System.Windows.Markup.XamlParseException)
        {
            return 1;
        }
    }

    protected override void OnSourceInitialized(EventArgs e)
    {
        base.OnSourceInitialized(e);
        var handle = new WindowInteropHelper(this).Handle;
        // The layered splash lets Windows pass clicks through to the windows underneath.
        nint style = GetWindowLongPtrW(handle, ExtendedStyle);
        SetWindowLongPtrW(handle, ExtendedStyle, (style | ToolWindow | TransparentToInput | NoActivate) & ~(nint)AppWindow);
    }

    private void UpdateStartup()
    {
        if (_closing) return;
        var state = (StartupState)_status.ReadInt32(0);
        if (_launcher.HasExited || state == StartupState.Cancelled || _elapsed.Elapsed >= StartupLimit)
        {
            Close();
            return;
        }

        double nowSec = _elapsed.Elapsed.TotalSeconds;
        bool visible = false;
        if (nowSec - _lastProbeSec >= 0.12)
        {
            _lastProbeSec = nowSec;
            visible = state == StartupState.ViewVisible;
            if (state >= StartupState.ViewCreated && _stage < 2)
            {
                _stage = 2;
                _stageEnteredSec = nowSec;
                StageLabel.Text = "Ouverture des fenêtres…";
            }
            else if (state >= StartupState.EngineReady && _stage < 1)
            {
                _stage = 1;
                _stageEnteredSec = nowSec;
                StageLabel.Text = "Chargement des comptes…";
            }
        }

        // Shared Unity presents each group after the first frame from every available account.
        if (visible)
        {
            _closing = true;
            _timer.Stop();
            if (!SystemParameters.ClientAreaAnimation)
            {
                LoadingProgress.Value = LoadingProgress.Maximum;
                Close();
                return;
            }

            var finish = new DoubleAnimation(LoadingProgress.Value, LoadingProgress.Maximum, TimeSpan.FromMilliseconds(160))
            {
                EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut }
            };
            finish.Completed += (_, _) =>
            {
                var fade = new DoubleAnimation(0, TimeSpan.FromMilliseconds(120));
                fade.Completed += (_, _) => { if (IsVisible) Close(); };
                SplashPanel.BeginAnimation(OpacityProperty, fade);
            };
            LoadingProgress.BeginAnimation(System.Windows.Controls.Primitives.RangeBase.ValueProperty, finish);
            return;
        }

        // Approach each milestone smoothly without showing progress beyond its limit.
        double stageSec = Math.Max(0, nowSec - _stageEnteredSec);
        double target = _stage switch
        {
            0 => 4.0 + 26.0 * (1.0 - Math.Exp(-stageSec / 2.5)),
            1 => 32.0 + 34.0 * (1.0 - Math.Exp(-stageSec / 4.5)),
            _ => Math.Min(94.0, 70.0 + 18.0 * (1.0 - Math.Exp(-stageSec / 3.0)))
        };
        double current = LoadingProgress.Value;
        if (target > current)
        {
            double step = Math.Max(0.18, (target - current) * 0.14);
            LoadingProgress.Value = Math.Min(target, current + step);
        }
    }

    protected override void OnClosed(EventArgs e)
    {
        _timer.Stop();
        base.OnClosed(e);
    }

    private static BitmapSource? ReadIcon(string executable)
    {
        if (SHDefExtractIconW(executable, 0, 0, out nint icon, 0, 128) != 0 || icon == 0) return null;
        try
        {
            var bitmap = Imaging.CreateBitmapSourceFromHIcon(icon, Int32Rect.Empty, BitmapSizeOptions.FromEmptyOptions());
            bitmap.Freeze();
            return bitmap;
        }
        finally
        {
            DestroyIcon(icon);
        }
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern int SHDefExtractIconW(string file, int iconIndex, uint flags, out nint largeIcon, nint smallIcon, uint size);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DestroyIcon(nint icon);

    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern nint GetWindowLongPtrW(nint window, int index);

    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern nint SetWindowLongPtrW(nint window, int index, nint value);
}
