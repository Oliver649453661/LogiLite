using System;
using System.IO;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;

namespace LogiLite
{
    public sealed class FlyoutWindow : Window
    {
        private readonly HidppClient _client;
        private readonly AppConfig _config;
        private readonly Action _requestRefresh;
        private readonly Action _requestExit;

        private MouseSnapshot _snapshot = new MouseSnapshot();
        private bool _isDark;
        private bool _busy;
        private bool _suppressSlider;
        private int _selectedPresetSlot;
        private int _pendingDpi;
        private bool _confirmFlashVisible;

        public DateTime LastDeactivatedUtc { get; private set; }

        // Dynamic Apple Sequoia Light / Dark brushes
        private readonly SolidColorBrush _bCanvas = new SolidColorBrush();
        private readonly SolidColorBrush _bCard = new SolidColorBrush();
        private readonly SolidColorBrush _bTrack = new SolidColorBrush();
        private readonly SolidColorBrush _bThumbActive = new SolidColorBrush();
        private readonly SolidColorBrush _bBorder = new SolidColorBrush();
        private readonly SolidColorBrush _bDivider = new SolidColorBrush();
        private readonly SolidColorBrush _bTextPrimary = new SolidColorBrush();
        private readonly SolidColorBrush _bTextSecondary = new SolidColorBrush();
        private readonly SolidColorBrush _bAccent = new SolidColorBrush();
        private readonly SolidColorBrush _bAccentTint = new SolidColorBrush();
        private readonly SolidColorBrush _bBadgeTint = new SolidColorBrush();
        private readonly SolidColorBrush _bRed = new SolidColorBrush();

        // UI Elements
        private Border _rootBorder;
        private TextBlock _txtDeviceName;
        private Ellipse _dotOnline;
        private ContentControl _connIconHost;
        private Button _btnRefresh;

        private TextBlock _txtBatteryPct;
        private Border _batOutline;
        private Border _batFillRect;
        private System.Windows.Shapes.Path _batBoltIcon;

        private TextBlock _txtLiveDpi;
        private Button[] _dpiSegButtons = new Button[5];
        private Slider _dpiSlider;
        private TextBox _txtCustomDpi;
        private Button _btnApplyCustom;
        private Button _btnSaveSlot;

        private Button[] _rateSegButtons = new Button[4];
        private readonly int[] _rateValues = new int[] { 125, 250, 500, 1000 };

        private Button _btnModeOnboard;
        private Button _btnModeHost;
        private TextBlock _txtOnboardMeta;
        private Button _btnFlashIcon;
        private Border _confirmBanner;
        private TextBlock _txtConfirmSummary;
        private Button _btnConfirmYes;
        private Button _btnConfirmNo;

        private CheckBox _chkAutoStart;
        private TextBlock _txtFooterStatus;
        private Button _btnThemeToggle;
        private Button _btnExit;

        private static readonly FontFamily AppleFont = new FontFamily("Segoe UI, Microsoft YaHei UI");

        public FlyoutWindow(HidppClient client, AppConfig config, Action requestRefresh, Action requestExit)
        {
            _client = client;
            _config = config;
            _requestRefresh = requestRefresh;
            _requestExit = requestExit;
            _selectedPresetSlot = _config.DefaultDpiIndex;
            _pendingDpi = _config.DpiPresets[_selectedPresetSlot];
            _isDark = _config.ResolveIsDarkTheme();

            Title = "LogiLite";
            WindowStyle = WindowStyle.None;
            AllowsTransparency = true;
            Background = Brushes.Transparent;
            ResizeMode = ResizeMode.NoResize;
            ShowInTaskbar = false;
            Topmost = true;
            SizeToContent = SizeToContent.Height;
            Width = 382; // 350px ultra-clean popover + 16px shadow margin each side
            FontFamily = AppleFont;
            SnapsToDevicePixels = true;
            UseLayoutRounding = true;
            TextOptions.SetTextFormattingMode(this, TextFormattingMode.Ideal);
            TextOptions.SetTextRenderingMode(this, TextRenderingMode.ClearType);

            ApplyPalette(_isDark);
            Content = BuildRootVisual();

            Deactivated += (s, e) =>
            {
                LastDeactivatedUtc = DateTime.UtcNow;
                Hide();
            };
            PreviewKeyDown += (s, e) =>
            {
                if (e.Key == Key.Escape)
                {
                    if (_confirmFlashVisible) HideConfirmBanner();
                    else Hide();
                }
            };
        }

        private void ApplyPalette(bool dark)
        {
            _isDark = dark;
            if (dark)
            {
                _bCanvas.Color = Color.FromRgb(28, 28, 30);
                _bCard.Color = Color.FromRgb(44, 44, 46);
                _bTrack.Color = Color.FromRgb(58, 58, 60);
                _bThumbActive.Color = Color.FromRgb(99, 99, 102);
                _bBorder.Color = Color.FromArgb(34, 255, 255, 255);
                _bDivider.Color = Color.FromArgb(24, 255, 255, 255);
                _bTextPrimary.Color = Color.FromRgb(245, 245, 247);
                _bTextSecondary.Color = Color.FromRgb(152, 152, 157);
                _bAccent.Color = Color.FromRgb(45, 148, 255);
                _bAccentTint.Color = Color.FromArgb(46, 10, 132, 255);
                _bBadgeTint.Color = Color.FromArgb(36, 10, 132, 255);
                _bRed.Color = Color.FromRgb(255, 69, 58);
            }
            else
            {
                _bCanvas.Color = Color.FromRgb(245, 245, 247);
                _bCard.Color = Color.FromRgb(255, 255, 255);
                _bTrack.Color = Color.FromRgb(232, 232, 237);
                _bThumbActive.Color = Color.FromRgb(255, 255, 255);
                _bBorder.Color = Color.FromArgb(26, 0, 0, 0);
                _bDivider.Color = Color.FromArgb(18, 0, 0, 0);
                _bTextPrimary.Color = Color.FromRgb(29, 29, 31);
                _bTextSecondary.Color = Color.FromRgb(110, 110, 115);
                _bAccent.Color = Color.FromRgb(0, 122, 255);
                _bAccentTint.Color = Color.FromArgb(24, 0, 122, 255);
                _bBadgeTint.Color = Color.FromArgb(22, 0, 122, 255);
                _bRed.Color = Color.FromRgb(255, 59, 48);
            }

            if (_btnThemeToggle != null)
            {
                _btnThemeToggle.Content = dark ? AppleIcons.Sun(_bTextSecondary, 15) : AppleIcons.Moon(_bTextSecondary, 14);
                _btnThemeToggle.ToolTip = dark ? "切换到浅色外观" : "切换到深色外观";
            }
            if (_rootBorder != null)
                RenderSnapshot();
        }

        private UIElement BuildRootVisual()
        {
            var outerMargin = new Grid { Margin = new Thickness(16, 14, 16, 18) };

            _rootBorder = new Border
            {
                Background = _bCanvas,
                BorderBrush = _bBorder,
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(18),
                Effect = new DropShadowEffect
                {
                    Color = Colors.Black,
                    BlurRadius = 26,
                    ShadowDepth = 6,
                    Opacity = 0.22,
                    Direction = 270
                }
            };

            var stack = new StackPanel { Margin = new Thickness(14, 14, 14, 12) };
            stack.Children.Add(BuildHeroHeader());
            stack.Children.Add(BuildDpiCard());
            stack.Children.Add(BuildHardwareCard());
            stack.Children.Add(BuildFooterBar());

            _rootBorder.Child = stack;
            outerMargin.Children.Add(_rootBorder);
            return outerMargin;
        }

        private UIElement BuildHeroHeader()
        {
            var card = MakeCard(new Thickness(0, 0, 0, 10));
            var grid = new Grid { Margin = new Thickness(13, 12, 13, 12) };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            // Left: Sculpted Dual-Layer Mouse Silhouette Badge
            var iconCircle = new Border
            {
                Width = 40,
                Height = 40,
                CornerRadius = new CornerRadius(20),
                Background = _bBadgeTint,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(0, 0, 11, 0),
                Child = AppleIcons.MouseHero(_bAccent, 23)
            };
            Grid.SetColumn(iconCircle, 0);
            grid.Children.Add(iconCircle);

            // Middle: Clean Device Name + Iconic Connection Indicator (dot + wave/usb/sleep glyph)
            var titleStack = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 8, 0) };
            _txtDeviceName = new TextBlock
            {
                Text = "PRO X Wireless",
                FontSize = 14.5,
                FontWeight = FontWeights.SemiBold,
                Foreground = _bTextPrimary,
                TextTrimming = TextTrimming.CharacterEllipsis
            };
            titleStack.Children.Add(_txtDeviceName);

            var statusRow = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 4, 0, 0) };
            _dotOnline = new Ellipse
            {
                Width = 6.5,
                Height = 6.5,
                Fill = _bAccent,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(0, 0, 6, 0)
            };
            statusRow.Children.Add(_dotOnline);

            _connIconHost = new ContentControl
            {
                Content = AppleIcons.Wireless(_bTextSecondary, 14),
                VerticalAlignment = VerticalAlignment.Center,
                ToolTip = "LIGHTSPEED 无线连接"
            };
            statusRow.Children.Add(_connIconHost);
            titleStack.Children.Add(statusRow);
            Grid.SetColumn(titleStack, 1);
            grid.Children.Add(titleStack);

            // Right: Crisp Battery Readout + Apple Battery Capsule + Circular Refresh Icon
            var rightRow = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };

            _txtBatteryPct = new TextBlock
            {
                Text = "--%",
                FontSize = 16.5,
                FontWeight = FontWeights.SemiBold,
                Foreground = _bTextPrimary,
                VerticalAlignment = VerticalAlignment.Center
            };
            rightRow.Children.Add(_txtBatteryPct);

            // Apple Vector Battery Capsule (28x14 + nub)
            var batWidget = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(6, 0, 10, 0),
                ToolTip = "电池电量"
            };
            _batOutline = new Border
            {
                Width = 28,
                Height = 14,
                CornerRadius = new CornerRadius(4),
                BorderBrush = _bTextSecondary,
                BorderThickness = new Thickness(1.3),
                Padding = new Thickness(1.8)
            };
            var batTrack = new Grid();
            _batFillRect = new Border
            {
                HorizontalAlignment = HorizontalAlignment.Left,
                CornerRadius = new CornerRadius(1.8),
                Background = _bTextPrimary,
                Width = 15
            };
            batTrack.Children.Add(_batFillRect);

            _batBoltIcon = new System.Windows.Shapes.Path
            {
                Data = Geometry.Parse("M 6,0 L 1,6 L 5,6 L 4,11 L 9,5 L 5,5 Z"),
                Fill = Brushes.White,
                Width = 8,
                Height = 9.5,
                Stretch = Stretch.Uniform,
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
                Visibility = Visibility.Collapsed
            };
            batTrack.Children.Add(_batBoltIcon);
            _batOutline.Child = batTrack;

            var batNub = new Border
            {
                Width = 2.2,
                Height = 5.5,
                CornerRadius = new CornerRadius(0, 1.5, 1.5, 0),
                Background = _bTextSecondary,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(1.2, 0, 0, 0)
            };
            batWidget.Children.Add(_batOutline);
            batWidget.Children.Add(batNub);
            rightRow.Children.Add(batWidget);

            _btnRefresh = MakeIconCircleButton(AppleIcons.Refresh(_bTextSecondary, 14), _bTrack, 28, "刷新硬件状态");
            _btnRefresh.Click += (s, e) =>
            {
                SetFooterStatus("···", _bTextSecondary);
                _requestRefresh();
            };
            rightRow.Children.Add(_btnRefresh);

            Grid.SetColumn(rightRow, 2);
            grid.Children.Add(rightRow);

            card.Child = grid;
            return card;
        }

        private UIElement BuildDpiCard()
        {
            var card = MakeCard(new Thickness(0, 0, 0, 10));
            var stack = new StackPanel { Margin = new Thickness(13, 12, 13, 13) };

            // Header: Optical Reticle Icon Badge (left) + Giant Crisp DPI Value (right)
            var topGrid = new Grid { Margin = new Thickness(0, 0, 0, 10) };
            topGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            topGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            topGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var dpiBadge = MakeSectionIconBadge(AppleIcons.DpiReticle(_bAccent, 17), _bBadgeTint, "指针灵敏度 (DPI)");
            Grid.SetColumn(dpiBadge, 0);
            topGrid.Children.Add(dpiBadge);

            var dpiValRow = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
            _txtLiveDpi = new TextBlock
            {
                Text = "4800",
                FontSize = 16,
                FontWeight = FontWeights.SemiBold,
                Foreground = _bAccent,
                VerticalAlignment = VerticalAlignment.Bottom
            };
            dpiValRow.Children.Add(_txtLiveDpi);
            dpiValRow.Children.Add(new TextBlock
            {
                Text = " DPI",
                FontSize = 11,
                FontWeight = FontWeights.Medium,
                Foreground = _bTextSecondary,
                VerticalAlignment = VerticalAlignment.Bottom,
                Margin = new Thickness(1, 0, 0, 1.5)
            });
            Grid.SetColumn(dpiValRow, 2);
            topGrid.Children.Add(dpiValRow);
            stack.Children.Add(topGrid);

            // 5-Segment Apple DPI Preset Bar
            var segTrack = new Border
            {
                Background = _bTrack,
                CornerRadius = new CornerRadius(9),
                Padding = new Thickness(3),
                Margin = new Thickness(0, 0, 0, 11)
            };
            var segGrid = new Grid();
            for (int i = 0; i < 5; i++)
            {
                segGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                int slotIdx = i;
                Button btn = MakeSegmentButton(_config.DpiPresets[i].ToString());
                btn.Click += (s, e) =>
                {
                    _selectedPresetSlot = slotIdx;
                    _config.DefaultDpiIndex = slotIdx;
                    _config.Save();
                    int target = _config.DpiPresets[slotIdx];
                    SetPendingDpiUi(target);
                    ApplyDpiAsync(target);
                };
                Grid.SetColumn(btn, i);
                _dpiSegButtons[i] = btn;
                segGrid.Children.Add(btn);
            }
            segTrack.Child = segGrid;
            stack.Children.Add(segTrack);

            // Sleek Apple DPI Slider
            _dpiSlider = new Slider
            {
                Minimum = 400,
                Maximum = 6400,
                TickFrequency = 50,
                IsSnapToTickEnabled = true,
                SmallChange = 50,
                LargeChange = 200,
                Value = Math.Max(400, Math.Min(6400, _pendingDpi)),
                Margin = new Thickness(2, 0, 2, 10),
                Style = BuildAppleSliderStyle()
            };
            _dpiSlider.ValueChanged += (s, e) =>
            {
                if (_suppressSlider) return;
                int v = (((int)Math.Round(_dpiSlider.Value) + 25) / 50) * 50;
                _pendingDpi = v;
                _txtCustomDpi.Text = v.ToString();
                _txtLiveDpi.Text = v.ToString();
            };
            _dpiSlider.PreviewMouseUp += (s, e) =>
            {
                int v = (((int)Math.Round(_dpiSlider.Value) + 25) / 50) * 50;
                ApplyDpiAsync(v);
            };
            stack.Children.Add(_dpiSlider);

            // Icon-Driven Fine-Tune Bar: [FineTune Glyph] [ 4800 ] .... [ ✓ ] [ Bookmark ]
            var fineGrid = new Grid();
            fineGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            fineGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(76) });
            fineGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            fineGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            fineGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var tuneIcon = new ContentControl
            {
                Content = AppleIcons.FineTune(_bTextSecondary, 15),
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(2, 0, 8, 0),
                ToolTip = "自定义精确 DPI（100–25600，步进 50）"
            };
            Grid.SetColumn(tuneIcon, 0);
            fineGrid.Children.Add(tuneIcon);

            var inputWrap = new Border
            {
                Background = _bTrack,
                CornerRadius = new CornerRadius(8),
                Height = 28,
                Padding = new Thickness(8, 0, 8, 0),
                VerticalAlignment = VerticalAlignment.Center
            };
            _txtCustomDpi = new TextBox
            {
                Text = _pendingDpi.ToString(),
                Background = Brushes.Transparent,
                BorderThickness = new Thickness(0),
                Foreground = _bTextPrimary,
                CaretBrush = _bAccent,
                FontSize = 12.5,
                FontWeight = FontWeights.SemiBold,
                HorizontalContentAlignment = HorizontalAlignment.Center,
                VerticalContentAlignment = VerticalAlignment.Center,
                MaxLength = 5,
                ToolTip = "输入 100–25600 后按回车或点右侧勾选"
            };
            _txtCustomDpi.KeyDown += (s, e) =>
            {
                if (e.Key == Key.Enter) ApplyTypedDpi();
            };
            inputWrap.Child = _txtCustomDpi;
            Grid.SetColumn(inputWrap, 1);
            fineGrid.Children.Add(inputWrap);

            _btnApplyCustom = MakeIconPillButton(AppleIcons.Check(_bAccent, 14), _bAccentTint, 34, 28, 8, "立即应用此 DPI");
            _btnApplyCustom.Margin = new Thickness(0, 0, 6, 0);
            _btnApplyCustom.Click += (s, e) => ApplyTypedDpi();
            Grid.SetColumn(_btnApplyCustom, 3);
            fineGrid.Children.Add(_btnApplyCustom);

            _btnSaveSlot = MakeIconPillButton(AppleIcons.SavePreset(_bTextPrimary, 14), _bTrack, 34, 28, 8, "存入当前选中 DPI 档位");
            _btnSaveSlot.Click += (s, e) =>
            {
                int val;
                if (!TryParseClampedDpi(_txtCustomDpi.Text, out val))
                {
                    SetFooterStatus("100–25600", _bRed);
                    return;
                }
                _config.DpiPresets[_selectedPresetSlot] = val;
                _config.Save();
                _dpiSegButtons[_selectedPresetSlot].Content = val.ToString();
                SetPendingDpiUi(val);
                SetFooterStatus(string.Format("#{0} → {1}", _selectedPresetSlot + 1, val), _bAccent);
                ApplyDpiAsync(val);
            };
            Grid.SetColumn(_btnSaveSlot, 4);
            fineGrid.Children.Add(_btnSaveSlot);

            stack.Children.Add(fineGrid);
            card.Child = stack;
            return card;
        }

        private UIElement BuildHardwareCard()
        {
            var card = MakeCard(new Thickness(0, 0, 0, 10));
            var stack = new StackPanel();

            // Row 1: Polling Rate ([Pulse Icon] | [ 125Hz | 250Hz | 500Hz | 1000Hz ])
            var rrGrid = new Grid { Margin = new Thickness(13, 11, 13, 11) };
            rrGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            rrGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

            var rrBadge = MakeSectionIconBadge(AppleIcons.PollingPulse(_bAccent, 17), _bBadgeTint, "回报率 (Polling Rate)");
            rrBadge.Margin = new Thickness(0, 0, 10, 0);
            Grid.SetColumn(rrBadge, 0);
            rrGrid.Children.Add(rrBadge);

            var rrTrack = new Border
            {
                Background = _bTrack,
                CornerRadius = new CornerRadius(9),
                Padding = new Thickness(3),
                VerticalAlignment = VerticalAlignment.Center
            };
            var rrSegGrid = new Grid();
            for (int i = 0; i < 4; i++)
            {
                rrSegGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                int hz = _rateValues[i];
                Button btn = MakeSegmentButton(hz + "Hz");
                btn.Click += (s, e) => ApplyReportRateAsync(hz);
                Grid.SetColumn(btn, i);
                _rateSegButtons[i] = btn;
                rrSegGrid.Children.Add(btn);
            }
            rrTrack.Child = rrSegGrid;
            Grid.SetColumn(rrTrack, 1);
            rrGrid.Children.Add(rrTrack);
            stack.Children.Add(rrGrid);

            // Apple Inset Hairline Divider
            stack.Children.Add(new Border { Height = 1, Background = _bDivider, Margin = new Thickness(13, 0, 13, 0) });

            // Row 2: Onboard Memory ([Chip Icon] [S1 · 2600]  [ Chip | Monitor ]  [ Flash-to-Chip ])
            var obStack = new StackPanel { Margin = new Thickness(13, 11, 13, 11) };
            var obGrid = new Grid();
            obGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            obGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            obGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            obGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var chipBadge = MakeSectionIconBadge(AppleIcons.Microchip(_bAccent, 17), _bBadgeTint, "硬件板载内存（断电/卸 G HUB 仍生效）");
            chipBadge.Margin = new Thickness(0, 0, 10, 0);
            Grid.SetColumn(chipBadge, 0);
            obGrid.Children.Add(chipBadge);

            _txtOnboardMeta = new TextBlock
            {
                Text = "S1 · --",
                FontSize = 11.5,
                FontWeight = FontWeights.Medium,
                Foreground = _bTextSecondary,
                VerticalAlignment = VerticalAlignment.Center,
                TextTrimming = TextTrimming.CharacterEllipsis,
                Margin = new Thickness(0, 0, 8, 0),
                ToolTip = "当前鼠标硬件槽位 1 存储的默认 DPI 与回报率"
            };
            Grid.SetColumn(_txtOnboardMeta, 1);
            obGrid.Children.Add(_txtOnboardMeta);

            // Iconic 2-Segment Mode Switch: [ Microchip (Onboard) | Display (Host) ]
            var modeTrack = new Border
            {
                Background = _bTrack,
                CornerRadius = new CornerRadius(9),
                Padding = new Thickness(3),
                Margin = new Thickness(0, 0, 8, 0),
                VerticalAlignment = VerticalAlignment.Center
            };
            var modeSegGrid = new Grid();
            modeSegGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(42) });
            modeSegGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(42) });

            _btnModeOnboard = MakeIconSegmentButton(AppleIcons.Microchip(_bTextSecondary, 15), "硬件板载模式（推荐，卸载 G HUB 后永久生效）");
            _btnModeOnboard.Click += (s, e) => ApplyOnboardModeAsync(true);
            Grid.SetColumn(_btnModeOnboard, 0);
            modeSegGrid.Children.Add(_btnModeOnboard);

            _btnModeHost = MakeIconSegmentButton(AppleIcons.HostDisplay(_bTextSecondary, 15), "主机软件模式");
            _btnModeHost.Click += (s, e) => ApplyOnboardModeAsync(false);
            Grid.SetColumn(_btnModeHost, 1);
            modeSegGrid.Children.Add(_btnModeHost);

            modeTrack.Child = modeSegGrid;
            Grid.SetColumn(modeTrack, 2);
            obGrid.Children.Add(modeTrack);

            // Flash-to-Onboard Tinted Icon Button
            _btnFlashIcon = MakeIconPillButton(AppleIcons.FlashToChip(_bAccent, 16), _bAccentTint, 36, 33, 9, "将当前 5 档 DPI 与回报率写入板载槽 1 并启用板载");
            _btnFlashIcon.Click += (s, e) =>
            {
                if (_confirmFlashVisible) HideConfirmBanner();
                else ShowConfirmBanner();
            };
            Grid.SetColumn(_btnFlashIcon, 3);
            obGrid.Children.Add(_btnFlashIcon);

            obStack.Children.Add(obGrid);

            // Compact Inline Confirmation Pill (zero modal popup!)
            _confirmBanner = new Border
            {
                Background = _bTrack,
                CornerRadius = new CornerRadius(10),
                Padding = new Thickness(10, 8, 10, 8),
                Margin = new Thickness(0, 10, 0, 0),
                Visibility = Visibility.Collapsed
            };
            var cGrid = new Grid();
            cGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            cGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            cGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            _txtConfirmSummary = new TextBlock
            {
                Text = "",
                FontSize = 11,
                FontWeight = FontWeights.Medium,
                Foreground = _bTextPrimary,
                TextWrapping = TextWrapping.Wrap,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(2, 0, 8, 0)
            };
            Grid.SetColumn(_txtConfirmSummary, 0);
            cGrid.Children.Add(_txtConfirmSummary);

            _btnConfirmNo = MakeIconPillButton(AppleIcons.Cross(_bTextSecondary, 13), _bCard, 30, 28, 8, "取消");
            _btnConfirmNo.Margin = new Thickness(0, 0, 6, 0);
            _btnConfirmNo.Click += (s, e) => HideConfirmBanner();
            Grid.SetColumn(_btnConfirmNo, 1);
            cGrid.Children.Add(_btnConfirmNo);

            _btnConfirmYes = MakeIconPillButton(AppleIcons.Check(Brushes.White, 14), _bAccent, 34, 28, 8, "确认写入板载并校验");
            _btnConfirmYes.Click += (s, e) =>
            {
                HideConfirmBanner();
                ExecuteFlashOnboardSlot1();
            };
            Grid.SetColumn(_btnConfirmYes, 2);
            cGrid.Children.Add(_btnConfirmYes);

            _confirmBanner.Child = cGrid;
            obStack.Children.Add(_confirmBanner);

            stack.Children.Add(obStack);
            card.Child = stack;
            return card;
        }

        private UIElement BuildFooterBar()
        {
            var grid = new Grid { Margin = new Thickness(4, 2, 4, 0) };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            // Left: Apple Toggle Switch + Power-On-Boot Glyph
            var autoRow = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                VerticalAlignment = VerticalAlignment.Center,
                ToolTip = "开机自动启动 LogiLite"
            };
            _chkAutoStart = new CheckBox
            {
                Style = BuildAppleToggleSwitchStyle(),
                VerticalAlignment = VerticalAlignment.Center,
                Cursor = Cursors.Hand
            };
            _chkAutoStart.Click += (s, e) =>
            {
                bool on = _chkAutoStart.IsChecked == true;
                AppConfig.SetAutoStart(on);
                SetFooterStatus(on ? "Auto-Start ON" : "Auto-Start OFF", _bTextSecondary);
            };
            autoRow.Children.Add(_chkAutoStart);

            var autoGlyph = new ContentControl
            {
                Content = AppleIcons.AutoStart(_bTextSecondary, 15),
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(7, 0, 0, 0)
            };
            autoRow.Children.Add(autoGlyph);
            Grid.SetColumn(autoRow, 0);
            grid.Children.Add(autoRow);

            // Center: Quiet status feedback
            _txtFooterStatus = new TextBlock
            {
                Text = "",
                FontSize = 11,
                FontWeight = FontWeights.Medium,
                Foreground = _bTextSecondary,
                VerticalAlignment = VerticalAlignment.Center,
                HorizontalAlignment = HorizontalAlignment.Center,
                TextTrimming = TextTrimming.CharacterEllipsis,
                Margin = new Thickness(8, 0, 8, 0)
            };
            Grid.SetColumn(_txtFooterStatus, 1);
            grid.Children.Add(_txtFooterStatus);

            // Right: Sun/Moon Theme Icon + Exit Icon
            _btnThemeToggle = MakeIconCircleButton(
                _isDark ? AppleIcons.Sun(_bTextSecondary, 15) : AppleIcons.Moon(_bTextSecondary, 14),
                _bTrack, 28, _isDark ? "切换到浅色外观" : "切换到深色外观");
            _btnThemeToggle.Margin = new Thickness(0, 0, 6, 0);
            _btnThemeToggle.Click += (s, e) =>
            {
                bool nextDark = !_isDark;
                _config.Theme = nextDark ? "dark" : "light";
                _config.Save();
                ApplyPalette(nextDark);
            };
            Grid.SetColumn(_btnThemeToggle, 2);
            grid.Children.Add(_btnThemeToggle);

            _btnExit = MakeIconCircleButton(AppleIcons.Quit(_bTextSecondary, 14), _bTrack, 28, "退出 LogiLite");
            _btnExit.Click += (s, e) => _requestExit();
            Grid.SetColumn(_btnExit, 3);
            grid.Children.Add(_btnExit);

            return grid;
        }

        private Border MakeCard(Thickness margin)
        {
            return new Border
            {
                Background = _bCard,
                BorderBrush = _bBorder,
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(14),
                Margin = margin,
                Effect = new DropShadowEffect
                {
                    Color = Colors.Black,
                    BlurRadius = 10,
                    ShadowDepth = 1.5,
                    Opacity = 0.055,
                    Direction = 270
                }
            };
        }

        private Border MakeSectionIconBadge(UIElement icon, Brush bg, string tooltip)
        {
            return new Border
            {
                Width = 30,
                Height = 30,
                CornerRadius = new CornerRadius(9),
                Background = bg,
                Child = icon,
                VerticalAlignment = VerticalAlignment.Center,
                ToolTip = tooltip
            };
        }

        private Button MakeSegmentButton(string label)
        {
            return new Button
            {
                Content = label,
                Height = 27,
                FontSize = 11.5,
                FontWeight = FontWeights.Medium,
                Foreground = _bTextSecondary,
                Background = Brushes.Transparent,
                BorderThickness = new Thickness(0),
                Cursor = Cursors.Hand,
                Template = BuildRoundedButtonTemplate(7)
            };
        }

        private Button MakeIconSegmentButton(UIElement icon, string tooltip)
        {
            return new Button
            {
                Content = icon,
                ToolTip = tooltip,
                Height = 27,
                Background = Brushes.Transparent,
                BorderThickness = new Thickness(0),
                Cursor = Cursors.Hand,
                Template = BuildRoundedButtonTemplate(7)
            };
        }

        private Button MakeIconPillButton(UIElement icon, Brush bg, double w, double h, int radius, string tooltip)
        {
            return new Button
            {
                Content = icon,
                ToolTip = tooltip,
                Width = w,
                Height = h,
                Background = bg,
                BorderThickness = new Thickness(0),
                Cursor = Cursors.Hand,
                Template = BuildRoundedButtonTemplate(radius)
            };
        }

        private Button MakeIconCircleButton(UIElement icon, Brush bg, double size, string tooltip)
        {
            return MakeIconPillButton(icon, bg, size, size, (int)(size / 2), tooltip);
        }

        private static ControlTemplate BuildRoundedButtonTemplate(int radius)
        {
            string xaml =
                "<ControlTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml' TargetType='Button'>" +
                "  <Border x:Name='bd' Background='{TemplateBinding Background}' CornerRadius='" + radius + "' Padding='{TemplateBinding Padding}' SnapsToDevicePixels='True'>" +
                "    <ContentPresenter HorizontalAlignment='Center' VerticalAlignment='Center'/>" +
                "  </Border>" +
                "  <ControlTemplate.Triggers>" +
                "    <Trigger Property='IsMouseOver' Value='True'><Setter TargetName='bd' Property='Opacity' Value='0.82'/></Trigger>" +
                "    <Trigger Property='IsPressed' Value='True'><Setter TargetName='bd' Property='Opacity' Value='0.66'/></Trigger>" +
                "    <Trigger Property='IsEnabled' Value='False'><Setter TargetName='bd' Property='Opacity' Value='0.38'/></Trigger>" +
                "  </ControlTemplate.Triggers>" +
                "</ControlTemplate>";
            return (ControlTemplate)XamlReader.Parse(xaml);
        }

        private Style BuildAppleSliderStyle()
        {
            string xaml =
                "<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml' TargetType='Slider'>" +
                "  <Setter Property='Height' Value='24'/>" +
                "  <Setter Property='Template'>" +
                "    <Setter.Value>" +
                "      <ControlTemplate TargetType='Slider'>" +
                "        <Grid VerticalAlignment='Center'>" +
                "          <Border Height='5' CornerRadius='2.5' Background='#388E8E93' VerticalAlignment='Center'/>" +
                "          <Track x:Name='PART_Track'>" +
                "            <Track.DecreaseRepeatButton>" +
                "              <RepeatButton Command='Slider.DecreaseLarge'>" +
                "                <RepeatButton.Template>" +
                "                  <ControlTemplate TargetType='RepeatButton'>" +
                "                    <Border Height='5' CornerRadius='2.5,0,0,2.5' Background='#007AFF' VerticalAlignment='Center'/>" +
                "                  </ControlTemplate>" +
                "                </RepeatButton.Template>" +
                "              </RepeatButton>" +
                "            </Track.DecreaseRepeatButton>" +
                "            <Track.IncreaseRepeatButton>" +
                "              <RepeatButton Command='Slider.IncreaseLarge'>" +
                "                <RepeatButton.Template>" +
                "                  <ControlTemplate TargetType='RepeatButton'>" +
                "                    <Border Height='5' Background='Transparent'/>" +
                "                  </ControlTemplate>" +
                "                </RepeatButton.Template>" +
                "              </RepeatButton>" +
                "            </Track.IncreaseRepeatButton>" +
                "            <Track.Thumb>" +
                "              <Thumb Cursor='Hand'>" +
                "                <Thumb.Template>" +
                "                  <ControlTemplate TargetType='Thumb'>" +
                "                    <Border Width='19' Height='19' CornerRadius='9.5' Background='White' BorderBrush='#26000000' BorderThickness='0.8'>" +
                "                      <Border.Effect><DropShadowEffect Color='Black' BlurRadius='6' ShadowDepth='1.5' Opacity='0.22' Direction='270'/></Border.Effect>" +
                "                    </Border>" +
                "                  </ControlTemplate>" +
                "                </Thumb.Template>" +
                "              </Thumb>" +
                "            </Track.Thumb>" +
                "          </Track>" +
                "        </Grid>" +
                "      </ControlTemplate>" +
                "    </Setter.Value>" +
                "  </Setter>" +
                "</Style>";
            return (Style)XamlReader.Parse(xaml);
        }

        private static Style BuildAppleToggleSwitchStyle()
        {
            string xaml =
                "<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml' TargetType='CheckBox'>" +
                "  <Setter Property='Template'>" +
                "    <Setter.Value>" +
                "      <ControlTemplate TargetType='CheckBox'>" +
                "        <Border x:Name='track' Width='36' Height='20' CornerRadius='10' Background='#488E8E93' SnapsToDevicePixels='True'>" +
                "          <Border x:Name='knob' Width='16' Height='16' CornerRadius='8' Background='White' HorizontalAlignment='Left' Margin='2,0,2,0'>" +
                "            <Border.Effect><DropShadowEffect Color='Black' BlurRadius='4' ShadowDepth='1' Opacity='0.20' Direction='270'/></Border.Effect>" +
                "          </Border>" +
                "        </Border>" +
                "        <ControlTemplate.Triggers>" +
                "          <Trigger Property='IsChecked' Value='True'>" +
                "            <Setter TargetName='track' Property='Background' Value='#007AFF'/>" +
                "            <Setter TargetName='knob' Property='HorizontalAlignment' Value='Right'/>" +
                "          </Trigger>" +
                "        </ControlTemplate.Triggers>" +
                "      </ControlTemplate>" +
                "    </Setter.Value>" +
                "  </Setter>" +
                "</Style>";
            return (Style)XamlReader.Parse(xaml);
        }

        public void ShowNearTray()
        {
            if (_config.Theme == "auto")
            {
                bool shouldDark = _config.ResolveIsDarkTheme();
                if (shouldDark != _isDark) ApplyPalette(shouldDark);
            }

            _chkAutoStart.IsChecked = AppConfig.IsAutoStartEnabled();
            HideConfirmBanner();
            RenderSnapshot();

            Show();
            UpdateLayout();

            var cursor = System.Windows.Forms.Cursor.Position;
            var screen = System.Windows.Forms.Screen.FromPoint(cursor).WorkingArea;

            double scaleX = 1.0, scaleY = 1.0;
            PresentationSource src = PresentationSource.FromVisual(this);
            if (src != null && src.CompositionTarget != null)
            {
                scaleX = src.CompositionTarget.TransformFromDevice.M11;
                scaleY = src.CompositionTarget.TransformFromDevice.M22;
            }

            double workRight = screen.Right * scaleX;
            double workBottom = screen.Bottom * scaleY;
            double workLeft = screen.Left * scaleX;
            double workTop = screen.Top * scaleY;

            double left = workRight - ActualWidth + 6;
            double top = workBottom - ActualHeight + 8;
            if (left < workLeft) left = workLeft;
            if (top < workTop) top = workTop;

            Left = left;
            Top = top;
            Activate();
        }

        public void UpdateSnapshot(MouseSnapshot snap)
        {
            if (!Dispatcher.CheckAccess())
            {
                Dispatcher.BeginInvoke(new Action<MouseSnapshot>(UpdateSnapshot), snap);
                return;
            }
            _snapshot = snap ?? new MouseSnapshot();
            RenderSnapshot();
        }

        private void RenderSnapshot()
        {
            if (_snapshot == null || !_snapshot.Connected)
            {
                _txtDeviceName.Text = "LogiLite";
                _dotOnline.Fill = _bTextSecondary;
                _connIconHost.Content = AppleIcons.SleepMoon(_bTextSecondary, 14);
                _connIconHost.ToolTip = "设备休眠或未连接";
                _txtBatteryPct.Text = "--%";
                _batFillRect.Width = 0;
                _batBoltIcon.Visibility = Visibility.Collapsed;
                _txtLiveDpi.Text = "--";
                return;
            }

            _txtDeviceName.Text = _snapshot.DeviceName;
            _dotOnline.Fill = _bAccent;
            if (_snapshot.IsWired)
            {
                _connIconHost.Content = AppleIcons.WiredUsb(_bTextSecondary, 14);
                _connIconHost.ToolTip = "USB 有线直连 · HID++ " + _snapshot.ProtocolVersion;
            }
            else
            {
                _connIconHost.Content = AppleIcons.Wireless(_bTextSecondary, 14);
                _connIconHost.ToolTip = "LIGHTSPEED 无线连接 · HID++ " + _snapshot.ProtocolVersion;
            }

            // Battery
            if (_snapshot.HasBattery)
            {
                int pct = Math.Max(0, Math.Min(100, _snapshot.BatteryPercent));
                bool charging = _snapshot.ChargingState == ChargingState.Recharging
                             || _snapshot.ChargingState == ChargingState.SlowCharging
                             || _snapshot.ChargingState == ChargingState.AlmostFull;

                _txtBatteryPct.Text = pct + "%";
                _batFillRect.Width = Math.Max(2.0, 21.8 * (pct / 100.0));
                _batBoltIcon.Visibility = charging ? Visibility.Visible : Visibility.Collapsed;

                if (charging)
                {
                    _batFillRect.Background = _bAccent;
                    _batOutline.BorderBrush = _bAccent;
                    _batOutline.ToolTip = "正在充电 (" + pct + "%)";
                }
                else if (pct <= _config.LowBatteryThreshold)
                {
                    _batFillRect.Background = _bRed;
                    _batOutline.BorderBrush = _bRed;
                    _batOutline.ToolTip = "电量偏低 (" + pct + "%)";
                }
                else
                {
                    // Pure theme-matched monochrome battery (Apple macOS Control Center style — no loud green!)
                    _batFillRect.Background = _bTextPrimary;
                    _batOutline.BorderBrush = _bTextSecondary;
                    _batOutline.ToolTip = _snapshot.ChargingState == ChargingState.Full ? "已充满 (100%)" : ("剩余电量 " + pct + "%");
                }
            }
            else
            {
                _txtBatteryPct.Text = "--%";
                _batFillRect.Width = 0;
            }

            // DPI Segments + Slider
            if (_snapshot.HasDpi)
                SetPendingDpiUi(_snapshot.CurrentDpi);

            for (int i = 0; i < 5; i++)
            {
                int p = _config.DpiPresets[i];
                _dpiSegButtons[i].Content = p.ToString();
                bool active = _snapshot.HasDpi && _snapshot.CurrentDpi == p;
                StyleSegmentButton(_dpiSegButtons[i], active);
                if (active) _selectedPresetSlot = i;
            }

            // Polling Rate Segments
            for (int i = 0; i < 4; i++)
            {
                int hz = _rateValues[i];
                bool supported = _snapshot.SupportedReportRatesHz.Count == 0 || _snapshot.SupportedReportRatesHz.Contains(hz);
                bool active = _snapshot.HasReportRate && _snapshot.CurrentReportRateHz == hz;
                _rateSegButtons[i].IsEnabled = supported && !_busy;
                StyleSegmentButton(_rateSegButtons[i], active);
            }

            // Onboard Mode Iconic Segments
            bool onboardActive = _snapshot.HasOnboardProfiles && _snapshot.IsOnboardMode;
            bool hostActive = _snapshot.HasOnboardProfiles && !_snapshot.IsOnboardMode;
            _btnModeOnboard.IsEnabled = _snapshot.HasOnboardProfiles && !_busy;
            _btnModeHost.IsEnabled = _snapshot.HasOnboardProfiles && !_busy;

            Brush obIconBrush = onboardActive ? (_isDark ? Brushes.White : _bAccent) : _bTextSecondary;
            Brush hostIconBrush = hostActive ? (_isDark ? Brushes.White : _bTextPrimary) : _bTextSecondary;
            _btnModeOnboard.Content = AppleIcons.Microchip(obIconBrush, 15);
            _btnModeHost.Content = AppleIcons.HostDisplay(hostIconBrush, 15);
            StyleIconSegmentButton(_btnModeOnboard, onboardActive);
            StyleIconSegmentButton(_btnModeHost, hostActive);

            if (_snapshot.OnboardSlot1Dpis != null && _snapshot.OnboardSlot1Dpis.Length == 5)
            {
                int defIdx = Math.Max(0, Math.Min(4, _snapshot.OnboardSlot1DefaultIndex));
                _txtOnboardMeta.Text = string.Format("S1 · {0} · {1}Hz",
                    _snapshot.OnboardSlot1Dpis[defIdx],
                    _snapshot.OnboardSlot1ReportRateHz);
                _txtOnboardMeta.ToolTip = string.Format("硬件板载槽 1: [{0}] 默认 {1} DPI · {2} Hz",
                    string.Join("/", _snapshot.OnboardSlot1Dpis),
                    _snapshot.OnboardSlot1Dpis[defIdx],
                    _snapshot.OnboardSlot1ReportRateHz);
            }
            else
            {
                _txtOnboardMeta.Text = _snapshot.HasOnboardProfiles ? "S1" : "--";
            }

            _btnFlashIcon.IsEnabled = _snapshot.HasOnboardProfiles && _snapshot.OnboardProfileFormat == 0x04 && !_busy;
        }

        private void StyleSegmentButton(Button btn, bool active)
        {
            if (active)
            {
                btn.Background = _bThumbActive;
                btn.Foreground = _isDark ? Brushes.White : _bTextPrimary;
                btn.FontWeight = FontWeights.SemiBold;
                btn.Effect = new DropShadowEffect
                {
                    Color = Colors.Black,
                    BlurRadius = 6,
                    ShadowDepth = 1,
                    Opacity = _isDark ? 0.25 : 0.10,
                    Direction = 270
                };
            }
            else
            {
                btn.Background = Brushes.Transparent;
                btn.Foreground = _bTextSecondary;
                btn.FontWeight = FontWeights.Medium;
                btn.Effect = null;
            }
        }

        private void StyleIconSegmentButton(Button btn, bool active)
        {
            if (active)
            {
                btn.Background = _bThumbActive;
                btn.Effect = new DropShadowEffect
                {
                    Color = Colors.Black,
                    BlurRadius = 6,
                    ShadowDepth = 1,
                    Opacity = _isDark ? 0.25 : 0.10,
                    Direction = 270
                };
            }
            else
            {
                btn.Background = Brushes.Transparent;
                btn.Effect = null;
            }
        }

        private void SetPendingDpiUi(int dpi)
        {
            _pendingDpi = dpi;
            _txtLiveDpi.Text = dpi.ToString();
            if (!_txtCustomDpi.IsFocused)
                _txtCustomDpi.Text = dpi.ToString();
            _suppressSlider = true;
            _dpiSlider.Value = Math.Max(_dpiSlider.Minimum, Math.Min(_dpiSlider.Maximum, dpi));
            _suppressSlider = false;
        }

        private static bool TryParseClampedDpi(string text, out int dpi)
        {
            dpi = 0;
            if (!int.TryParse((text ?? "").Trim(), out dpi)) return false;
            if (dpi < 100 || dpi > 25600) return false;
            dpi = ((dpi + 25) / 50) * 50;
            return true;
        }

        private void ApplyTypedDpi()
        {
            int val;
            if (!TryParseClampedDpi(_txtCustomDpi.Text, out val))
            {
                SetFooterStatus("100–25600", _bRed);
                return;
            }
            SetPendingDpiUi(val);
            ApplyDpiAsync(val);
        }

        private void ShowConfirmBanner()
        {
            int hz = _snapshot.HasReportRate ? _snapshot.CurrentReportRateHz : _config.PreferredReportRateHz;
            int defIdx = Math.Max(0, Math.Min(4, _selectedPresetSlot));
            _txtConfirmSummary.Text = string.Format("→ S1 [{0}] ({1} · {2}Hz)",
                string.Join("/", _config.DpiPresets), _config.DpiPresets[defIdx], hz);
            _confirmFlashVisible = true;
            _confirmBanner.Visibility = Visibility.Visible;
        }

        private void HideConfirmBanner()
        {
            _confirmFlashVisible = false;
            if (_confirmBanner != null) _confirmBanner.Visibility = Visibility.Collapsed;
        }

        private void SetBusy(bool busy)
        {
            _busy = busy;
            _btnRefresh.IsEnabled = !busy;
            _btnApplyCustom.IsEnabled = !busy;
            _btnSaveSlot.IsEnabled = !busy;
            _btnFlashIcon.IsEnabled = !busy;
            _dpiSlider.IsEnabled = !busy;
            foreach (var b in _dpiSegButtons) b.IsEnabled = !busy;
            foreach (var b in _rateSegButtons) b.IsEnabled = !busy;
        }

        private void SetFooterStatus(string msg, Brush color)
        {
            if (!Dispatcher.CheckAccess())
            {
                Dispatcher.BeginInvoke(new Action<string, Brush>(SetFooterStatus), msg, color);
                return;
            }
            _txtFooterStatus.Text = msg;
            _txtFooterStatus.Foreground = color;
        }

        private void RunAsync(string workingText, string okText, Func<string> action)
        {
            if (_busy) return;
            SetBusy(true);
            SetFooterStatus(workingText, _bTextSecondary);
            ThreadPool.QueueUserWorkItem(_ =>
            {
                string err = null;
                try { err = action(); }
                catch (Exception ex) { err = ex.Message; }

                Dispatcher.BeginInvoke(new Action(() =>
                {
                    SetBusy(false);
                    if (string.IsNullOrEmpty(err))
                    {
                        SetFooterStatus(okText, _bAccent);
                        _requestRefresh();
                    }
                    else
                    {
                        SetFooterStatus(err, _bRed);
                    }
                }));
            });
        }

        private void ApplyDpiAsync(int dpi)
        {
            dpi = ((dpi + 25) / 50) * 50;
            RunAsync("···", dpi + " DPI", () =>
            {
                string err;
                return _client.SetDpi(dpi, out err) ? null : err;
            });
        }

        private void ApplyReportRateAsync(int hz)
        {
            _config.PreferredReportRateHz = hz;
            _config.Save();
            RunAsync("···", hz + " Hz", () =>
            {
                string err;
                return _client.SetReportRateHz(hz, out err) ? null : err;
            });
        }

        private void ApplyOnboardModeAsync(bool onboard)
        {
            RunAsync("···", onboard ? "S1 ON" : "HOST", () =>
            {
                string err;
                if (!_client.SetOnboardMode(onboard, out err)) return err;
                if (onboard) _client.SetCurrentOnboardSlot(1, out err);
                return null;
            });
        }

        private void ExecuteFlashOnboardSlot1()
        {
            int hz = _snapshot.HasReportRate ? _snapshot.CurrentReportRateHz : _config.PreferredReportRateHz;
            int defIdx = Math.Max(0, Math.Min(4, _selectedPresetSlot));
            int[] presets = (int[])_config.DpiPresets.Clone();

            RunAsync("Flashing S1···", "S1 ✓", () =>
            {
                string err;
                if (!_client.WriteOnboardSlot1(presets, defIdx, hz, true, out err))
                    return err;
                _client.SetDpi(presets[defIdx], out err);
                return null;
            });
        }

        public void RenderOffscreenToPng(string pngPath, MouseSnapshot snap, double dpi = 144.0)
        {
            _snapshot = snap ?? new MouseSnapshot();
            _chkAutoStart.IsChecked = AppConfig.IsAutoStartEnabled();
            RenderSnapshot();

            var root = (FrameworkElement)Content;
            root.Measure(new Size(Width, double.PositiveInfinity));
            double desiredH = Math.Ceiling(root.DesiredSize.Height);
            root.Arrange(new Rect(0, 0, Width, desiredH));
            root.UpdateLayout();

            int pxW = (int)Math.Ceiling(Width * dpi / 96.0);
            int pxH = (int)Math.Ceiling(desiredH * dpi / 96.0);
            var rtb = new RenderTargetBitmap(pxW, pxH, dpi, dpi, PixelFormats.Pbgra32);
            rtb.Render(root);

            var enc = new PngBitmapEncoder();
            enc.Frames.Add(BitmapFrame.Create(rtb));
            using (var fs = File.Create(pngPath))
            {
                enc.Save(fs);
            }
        }
    }
}
