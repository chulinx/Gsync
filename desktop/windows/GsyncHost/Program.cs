using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Net.Http;
using System.Threading.Tasks;
using System.Windows.Forms;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

namespace GsyncHost
{
    /// <summary>
    /// Windows 原生外壳：WebView2 窗口承载配置页，同时拉起内置的 gsync 守护进程。
    /// </summary>
    static class Program
    {
        private const string UiUrl = "http://127.0.0.1:47120";

        [STAThread]
        static void Main()
        {
            ApplicationConfiguration.Initialize();
            using var form = new MainForm();
            Application.Run(form);
        }

        internal static Process? StartDaemon()
        {
            var exe = Path.Combine(AppContext.BaseDirectory, "gsync-core.exe");
            if (!File.Exists(exe)) return null;

            var psi = new ProcessStartInfo(exe, "daemon --no-open")
            {
                UseShellExecute = false,
                CreateNoWindow = true,
                WorkingDirectory = AppContext.BaseDirectory,
            };
            psi.Environment["GSYNC_NO_BROWSER"] = "1";
            try { return Process.Start(psi); } catch { return null; }
        }

        internal static async Task<bool> WaitForUiAsync(int timeoutMs = 15000)
        {
            using var http = new HttpClient { Timeout = TimeSpan.FromMilliseconds(400) };
            var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
            while (DateTime.UtcNow < deadline)
            {
                try
                {
                    var resp = await http.GetAsync(UiUrl);
                    if (resp.IsSuccessStatusCode) return true;
                }
                catch { /* 服务还没起来 */ }
                await Task.Delay(250);
            }
            return false;
        }
    }

    sealed class MainForm : Form
    {
        private readonly WebView2 _web = new() { Dock = DockStyle.Fill };
        private Process? _daemon;

        public MainForm()
        {
            Text = "游戏存档同步";
            Width = 1120;
            Height = 800;
            MinimumSize = new Size(440, 600);
            StartPosition = FormStartPosition.CenterScreen;

            Controls.Add(_web);
            Load += async (_, _) => await InitAsync();
            FormClosing += (_, _) => _daemon?.Kill();
        }

        private async Task InitAsync()
        {
            var dataDir = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Gsync", "WebView2");
            var env = await CoreWebView2Environment.CreateAsync(null, dataDir);
            await _web.EnsureCoreWebView2Async(env);
            _web.CoreWebView2.Settings.AreDefaultContextMenusEnabled = false;
            _web.CoreWebView2.Settings.IsStatusBarEnabled = false;

            if (!await Program.WaitForUiAsync(600))
            {
                _daemon = Program.StartDaemon();
            }

            if (!await Program.WaitForUiAsync())
            {
                MessageBox.Show(this, "本地服务没有启动成功（127.0.0.1:47120）", "Gsync",
                    MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            _web.Source = new Uri("http://127.0.0.1:47120");
        }
    }
}
