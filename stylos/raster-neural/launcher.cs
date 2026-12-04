using System;
using System.Diagnostics;
using System.IO;
using System.Reflection;

class Recognition {
    static string Quote(string value) { return "\"" + value + "\""; }
    static int Main(string[] args) {
        if (args.Length != 2 || IntPtr.Size != 8) return 2;
        string folder = AppDomain.CurrentDomain.BaseDirectory;
        string method = Path.GetFileNameWithoutExtension(Assembly.GetExecutingAssembly().Location);
        string env = method == "StylosDeepSketch64" ? "STYLOS_DEEP_SKETCH_PYTHON" : "STYLOS_INVOLUTION_PYTHON";
        string python = Environment.GetEnvironmentVariable(env);

        string log = Path.Combine(Path.GetTempPath(), "StylosRasterLines.log");
        try {
            if (String.IsNullOrEmpty(python)) throw new InvalidOperationException("Configure "+env+" with the x64 inference environment.");
            var info = new ProcessStartInfo(python, Quote(Path.Combine(folder,method+".py")) + " " + method + " " +
                Quote(Path.GetFullPath(args[0])) + " " + Quote(Path.GetFullPath(args[1])));
            info.UseShellExecute=false; info.CreateNoWindow=true; info.RedirectStandardError=true;
            using (var child = Process.Start(info)) {
                string error=child.StandardError.ReadToEnd();child.WaitForExit();
                if(child.ExitCode < 0 && String.IsNullOrEmpty(Environment.GetEnvironmentVariable("STYLOS_NEURAL_DEVICE"))) {
                    info.EnvironmentVariables["STYLOS_NEURAL_DEVICE"]="cpu";
                    using(var retry=Process.Start(info)){
                        error+="\r\nCPU retry\r\n"+retry.StandardError.ReadToEnd();retry.WaitForExit();
                        File.WriteAllText(log,error);return retry.ExitCode;
                    }
                }
                if(child.ExitCode!=0) File.WriteAllText(log,error);
                return child.ExitCode;
            }
        } catch(Exception error) { File.WriteAllText(log,error.ToString());return 1; }
    }
}
