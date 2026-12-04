using System;
using System.Drawing;
using System.Threading;
using System.Windows.Forms;
using System.Windows.Threading;
using Microsoft.Win32;

namespace LogiLite
{
    public sealed class TrayAppController : IDisposable
    {
        private readonly HidppClient _client = new HidppClient();
        private readonly AppConfig _config;
        private readonly FlyoutWindow _flyout;
        private readonly NotifyIcon _trayIcon;
        private readonly ContextMenuStrip _menu;
        private readonly DispatcherTimer _pollTimer;
        private readonly EventWaitHandle _showEvent;
        private RegisteredWaitHandle _showWaitHandle;

        private MouseSnapshot _lastSnapshot = new MouseSnapshot();
        private Icon _currentIcon;
        private bool _lowBatteryNotified;
        private int _refreshing;

        public TrayAppController()
        {
            _config = AppConfig.Load();
            _flyout = new FlyoutWindow(_client, _config, RefreshAsync, ExitApp);

            _menu = new ContextMenuStrip();
            BuildContextMenu();

            _currentIcon = TrayIconRenderer.CreateBatteryIcon(null, _config.LowBatteryThreshold);
            _trayIcon = new NotifyIcon
            {
                Icon = _currentIcon,
                Text = "LogiLite — 正在检测设备...",
                ContextMenuStrip = _menu,
                Visible = true
            };
            _trayIcon.MouseUp += OnTrayMouseUp;

            _pollTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromSeconds(_config.PollIntervalSeconds)
            };
            _pollTimer.Tick += (s, e) => RefreshAsync();
            _pollTimer.Start();

            SystemEvents.PowerModeChanged += OnPowerModeChanged;

            _showEvent = new EventWaitHandle(false, EventResetMode.AutoReset, "Local\\LogiLite_ShowFlyout_Event");
            _showWaitHandle = ThreadPool.RegisterWaitForSingleObject(_showEvent, (state, timedOut) =>
            {
                if (!timedOut && _flyout != null && _flyout.Dispatcher != null && !_flyout.Dispatcher.HasShutdownStarted)
                {
                    _flyout.Dispatcher.BeginInvoke(new Action(() =>
                    {
                        _flyout.UpdateSnapshot(_lastSnapshot);
                        _flyout.ShowNearTray();
                        RefreshAsync();
                    }));
                }
            }, null, -1, false);

            RefreshAsync();
        }

        private void OnTrayMouseUp(object sender, MouseEventArgs e)
        {
            if (e.Button != MouseButtons.Left) return;

            // Smooth macOS-like toggle: if flyout just closed on click-away <220ms ago, keep closed
            if ((DateTime.UtcNow - _flyout.LastDeactivatedUtc).TotalMilliseconds < 220)
                return;

            if (_flyout.IsVisible)
            {
                _flyout.Hide();
            }
            else
            {
                _flyout.UpdateSnapshot(_lastSnapshot);
                _flyout.ShowNearTray();
                RefreshAsync();
            }
        }

        private void OnPowerModeChanged(object sender, PowerModeChangedEventArgs e)
        {
            if (e.Mode == PowerModes.Resume)
                RefreshAsync();
        }

        private void BuildContextMenu()
        {
            _menu.Items.Clear();

            string header = (_lastSnapshot != null && _lastSnapshot.Connected)
                ? string.Format("{0} · {1}% · {2} DPI",
                    _lastSnapshot.DeviceName,
                    _lastSnapshot.HasBattery ? _lastSnapshot.BatteryPercent.ToString() : "--",
                    _lastSnapshot.HasDpi ? _lastSnapshot.CurrentDpi.ToString() : "--")
                : "未检测到在线罗技鼠标";

            _menu.Items.Add(new ToolStripMenuItem(header) { Enabled = false });
            _menu.Items.Add(new ToolStripSeparator());

            var openItem = new ToolStripMenuItem("打开控制面板");
            openItem.Click += (s, e) =>
            {
                _flyout.UpdateSnapshot(_lastSnapshot);
                _flyout.ShowNearTray();
                RefreshAsync();
            };
            _menu.Items.Add(openItem);

            var dpiMenu = new ToolStripMenuItem("快速切换 DPI");
            for (int i = 0; i < _config.DpiPresets.Length; i++)
            {
                int dpi = _config.DpiPresets[i];
                var item = new ToolStripMenuItem(dpi + " DPI")
                {
                    Checked = (_lastSnapshot != null && _lastSnapshot.HasDpi && _lastSnapshot.CurrentDpi == dpi)
                };
                item.Click += (s, e) =>
                {
                    ThreadPool.QueueUserWorkItem(_ =>
                    {
                        string err;
                        _client.SetDpi(dpi, out err);
                        RefreshAsync();
                    });
                };
                dpiMenu.DropDownItems.Add(item);
            }
            _menu.Items.Add(dpiMenu);

            var rrMenu = new ToolStripMenuItem("回报率");
            foreach (int hz in new int[] { 125, 250, 500, 1000 })
            {
                int rate = hz;
                var item = new ToolStripMenuItem(rate + " Hz")
                {
                    Checked = (_lastSnapshot != null && _lastSnapshot.HasReportRate && _lastSnapshot.CurrentReportRateHz == rate)
                };
                item.Click += (s, e) =>
                {
                    ThreadPool.QueueUserWorkItem(_ =>
                    {
                        string err;
                        _client.SetReportRateHz(rate, out err);
                        RefreshAsync();
                    });
                };
                rrMenu.DropDownItems.Add(item);
            }
            _menu.Items.Add(rrMenu);

            var refreshItem = new ToolStripMenuItem("立即刷新");
            refreshItem.Click += (s, e) => RefreshAsync();
            _menu.Items.Add(refreshItem);

            _menu.Items.Add(new ToolStripSeparator());
            var exitItem = new ToolStripMenuItem("退出 LogiLite");
            exitItem.Click += (s, e) => ExitApp();
            _menu.Items.Add(exitItem);
        }

        private void RefreshAsync()
        {
            if (Interlocked.CompareExchange(ref _refreshing, 1, 0) != 0)
                return;

            ThreadPool.QueueUserWorkItem(_ =>
            {
                MouseSnapshot snap = null;
                try
                {
                    snap = _client.ReadSnapshot();
                }
                finally
                {
                    Interlocked.Exchange(ref _refreshing, 0);
                }

                if (_flyout != null && _flyout.Dispatcher != null && !_flyout.Dispatcher.HasShutdownStarted)
                {
                    _flyout.Dispatcher.BeginInvoke(new Action<MouseSnapshot>(ApplySnapshotOnUi), snap);
                }
            });
        }

        private void ApplySnapshotOnUi(MouseSnapshot snap)
        {
            _lastSnapshot = snap ?? new MouseSnapshot();

            Icon nextIcon = TrayIconRenderer.CreateBatteryIcon(_lastSnapshot, _config.LowBatteryThreshold);
            Icon oldIcon = _currentIcon;
            _currentIcon = nextIcon;
            _trayIcon.Icon = nextIcon;
            if (oldIcon != null) oldIcon.Dispose();

            string tip;
            if (_lastSnapshot.Connected)
            {
                string modeTag = _lastSnapshot.HasOnboardProfiles
                    ? (_lastSnapshot.IsOnboardMode ? "板载" : "主机")
                    : "";
                string chgTag = (_lastSnapshot.ChargingState == ChargingState.Recharging || _lastSnapshot.ChargingState == ChargingState.SlowCharging)
                    ? "⚡" : "";
                tip = string.Format("{0}\n电量 {1}%{2} · {3} DPI · {4}Hz · {5}",
                    _lastSnapshot.DeviceName,
                    _lastSnapshot.HasBattery ? _lastSnapshot.BatteryPercent.ToString() : "--",
                    chgTag,
                    _lastSnapshot.HasDpi ? _lastSnapshot.CurrentDpi.ToString() : "--",
                    _lastSnapshot.HasReportRate ? _lastSnapshot.CurrentReportRateHz.ToString() : "--",
                    modeTag);
            }
            else
            {
                tip = "LogiLite — 鼠标休眠或未连接";
            }
            _trayIcon.Text = tip.Length > 63 ? tip.Substring(0, 63) : tip;

            BuildContextMenu();
            _flyout.UpdateSnapshot(_lastSnapshot);

            if (_lastSnapshot.Connected && _lastSnapshot.HasBattery)
            {
                bool discharging = _lastSnapshot.ChargingState == ChargingState.Discharging;
                if (discharging && _lastSnapshot.BatteryPercent <= _config.LowBatteryThreshold)
                {
                    if (!_lowBatteryNotified)
                    {
                        _lowBatteryNotified = true;
                        _trayIcon.ShowBalloonTip(4000, "LogiLite 低电量提醒",
                            string.Format("{0} 剩余电量 {1}%，请及时充电。", _lastSnapshot.DeviceName, _lastSnapshot.BatteryPercent),
                            ToolTipIcon.Warning);
                    }
                }
                else if (_lastSnapshot.BatteryPercent > _config.LowBatteryThreshold + 5)
                {
                    _lowBatteryNotified = false;
                }
            }
        }

        private void ExitApp()
        {
            Dispose();
            if (System.Windows.Application.Current != null)
                System.Windows.Application.Current.Shutdown();
        }

        public void Dispose()
        {
            SystemEvents.PowerModeChanged -= OnPowerModeChanged;
            if (_showWaitHandle != null) _showWaitHandle.Unregister(null);
            if (_showEvent != null) _showEvent.Dispose();
            if (_pollTimer != null) _pollTimer.Stop();
            if (_trayIcon != null)
            {
                _trayIcon.Visible = false;
                _trayIcon.Dispose();
            }
            if (_menu != null) _menu.Dispose();
            if (_currentIcon != null) _currentIcon.Dispose();
            if (_flyout != null) _flyout.Close();
        }
    }
}
