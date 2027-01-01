// Classic Trilogy Enhanced - entry point.

using System;
using System.Threading;
using System.Windows.Forms;

namespace Cte
{
    internal static class Program
    {
        [STAThread]
        private static void Main(string[] args)
        {
            // One launcher at a time
            bool created;
            using (var mutex = new Mutex(true, "ClassicTrilogyEnhancedLauncher", out created))
            {
                if (!created)
                {
                    // A just-updated launcher may start while the old one is still closing
                    try { if (!mutex.WaitOne(TimeSpan.FromSeconds(5))) return; }
                    catch (AbandonedMutexException) { }
                }
                App.SpacedName();
                Log.StartSession();
                if (args.Length == 2 && args[0] == "play") MainForm.PlayFirst = args[1];   // the version before this one updated itself on the way to a game
                Application.EnableVisualStyles();
                Application.SetCompatibleTextRenderingDefault(false);
                Application.ThreadException += (s, e) => Fatal(e.Exception);
                AppDomain.CurrentDomain.UnhandledException += (s, e) => Fatal(e.ExceptionObject as Exception);
                Application.Run(new MainForm());
                try { mutex.ReleaseMutex(); } catch { }
            }
        }

        private static void Fatal(Exception e)
        {
            Log.Write("Unexpected error: " + e);
            Dialog.Show(null, "Unexpected error:\n\n" + (e != null ? e.Message : "unknown"),
                App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
    }
}
