using System;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace AdvancedTimeSheet
{
    internal static class ProjectFiles
    {
        private const uint Attributes = 0x80, ShareAll = 7, BackupSemantics = 0x02000000;

        [StructLayout(LayoutKind.Sequential)]
        private struct FileIdInfo
        {
            internal ulong Volume, Low, High;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct LegacyInfo
        {
            internal uint Attribute, CreatedLo, CreatedHi, AccessLo, AccessHi, WrittenLo, WrittenHi,
                Volume, LengthHigh, LengthLow, Links, High, Low;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct FileIdDescriptor
        {
            internal uint Size, Type;
            internal ulong Low, High;
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern SafeFileHandle CreateFile(string path, uint access, uint share, IntPtr security,
            uint disposition, uint flags, IntPtr template);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool GetFileInformationByHandleEx(SafeFileHandle file, int type, out FileIdInfo info, uint size);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool GetFileInformationByHandle(SafeFileHandle file, out LegacyInfo info);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern SafeFileHandle OpenFileById(SafeFileHandle volumeHint, ref FileIdDescriptor id,
            uint access, uint share, IntPtr security, uint flags);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern uint GetFinalPathNameByHandle(SafeFileHandle file, StringBuilder path, uint size, uint flags);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern bool GetVolumePathName(string path, StringBuilder volume, uint size);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern bool GetVolumeNameForVolumeMountPoint(string root, StringBuilder volume, uint size);

        private static SafeFileHandle Open(string path) =>
            CreateFile(path, Attributes, ShareAll, IntPtr.Zero, 3, BackupSemantics, IntPtr.Zero);

        internal static bool IsRecyclePath(string path) =>
            !string.IsNullOrEmpty(path) && Array.Exists(path.Split('\\', '/'), component =>
                string.Equals(component.TrimEnd(' ', '.'), "$RECYCLE.BIN", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(component.TrimEnd(' ', '.'), "RECYCLER", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(component.TrimEnd(' ', '.'), "RECYCLED", StringComparison.OrdinalIgnoreCase));

        private static string FinalPath(SafeFileHandle file)
        {
            if (file == null || file.IsInvalid) return null;
            var buffer = new StringBuilder(1024);
            uint size = GetFinalPathNameByHandle(file, buffer, (uint)buffer.Capacity, 0);
            if (size >= buffer.Capacity && size < 32768)
            {
                buffer.EnsureCapacity((int)size + 1);
                size = GetFinalPathNameByHandle(file, buffer, (uint)buffer.Capacity, 0);
            }
            if (size == 0 || size >= buffer.Capacity) return null;
            var path = buffer.ToString();
            if (path.StartsWith(@"\\?\UNC\", StringComparison.OrdinalIgnoreCase)) return @"\\" + path.Substring(8);
            return path.StartsWith(@"\\?\", StringComparison.Ordinal) ? path.Substring(4) : path;
        }

        // Verify the opened path, including junction and symlink targets.
        internal static string ValidLocation(string path, bool newFile = false)
        {
            if (string.IsNullOrWhiteSpace(path) || IsRecyclePath(path)) return null;
            try
            {
                path = Path.GetFullPath(path);
                if (IsRecyclePath(path)) return null;
                string target = newFile && !File.Exists(path) ? Path.GetDirectoryName(path) : path;
                using (var handle = Open(target))
                {
                    string actual = FinalPath(handle);
                    if (actual == null || IsRecyclePath(actual)) return null;
                    return target == path ? actual : Path.Combine(actual, Path.GetFileName(path));
                }
            }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException ||
                error is ArgumentException || error is NotSupportedException || error is EntryPointNotFoundException)
            { return null; }
        }

        internal static string Relative(string directory, string path)
        {
            if (string.IsNullOrEmpty(directory) || string.IsNullOrEmpty(path)) return null;
            var root = Path.GetFullPath(directory).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar) +
                Path.DirectorySeparatorChar;
            var full = Path.GetFullPath(path);
            return full.StartsWith(root, StringComparison.OrdinalIgnoreCase) && full.Length > root.Length
                ? full.Substring(root.Length) : null;
        }

        internal static string Within(string directory, string relative)
        {
            if (string.IsNullOrEmpty(relative) || Path.IsPathRooted(relative)) return null;
            string path = Path.GetFullPath(Path.Combine(directory, relative));
            return Relative(directory, path) == null ? null : path;
        }

        internal static string LocalVolume(string path)
        {
            if (path.StartsWith(@"\\", StringComparison.Ordinal)) return null;
            try
            {
                var mount = new StringBuilder(1024);
                var name = new StringBuilder(128);
                return GetVolumePathName(path, mount, (uint)mount.Capacity) &&
                    GetVolumeNameForVolumeMountPoint(mount.ToString(), name, (uint)name.Capacity) ? name.ToString() : null;
            }
            catch (EntryPointNotFoundException) { return null; }
        }

        internal static string Identity(string path, out string volume)
        {
            volume = null;
            if (string.IsNullOrEmpty(path)) return null;
            using (var file = Open(path)) return Identity(file, out volume);
        }

        internal static string LegacyIdentity(string path)
        {
            using (var file = Open(path))
                return !file.IsInvalid && GetFileInformationByHandle(file, out LegacyInfo info)
                    ? info.Volume.ToString("X8") + info.High.ToString("X8") + info.Low.ToString("X8") : null;
        }

        private static SafeFileHandle OpenIdentity(SafeFileHandle volume, FileIdDescriptor id)
        {
            var file = OpenFileById(volume, ref id, Attributes, ShareAll, IntPtr.Zero, BackupSemantics);
            if (file == null || !file.IsInvalid || id.Type != 2 || id.High != 0) return file;
            file.Dispose();
            id.Type = 0;
            return OpenFileById(volume, ref id, Attributes, ShareAll, IntPtr.Zero, BackupSemantics);
        }

        private static string Identity(SafeFileHandle file, out string volume)
        {
            volume = null;
            if (file == null || file.IsInvalid) return null;
            try
            {
                if (GetFileInformationByHandleEx(file, 18, out FileIdInfo id, 24) && (id.Low != 0 || id.High != 0))
                {
                    volume = id.Volume.ToString("X16");
                    return id.Low.ToString("X16") + id.High.ToString("X16");
                }
            }
            catch (EntryPointNotFoundException) { }
            if (!GetFileInformationByHandle(file, out LegacyInfo old) || (old.High == 0 && old.Low == 0)) return null;
            volume = old.Volume.ToString("X8");
            return old.High.ToString("X8") + old.Low.ToString("X8");
        }

        internal static string FindById(string original, string mount, string volume, string identity)
        {
            if (string.IsNullOrEmpty(identity) || string.IsNullOrEmpty(volume) ||
                original.StartsWith(@"\\", StringComparison.Ordinal)) return null;
            bool extended = identity.Length == 32;
            if (!extended && identity.Length != 16) return null;
            if (!ulong.TryParse(identity.Substring(0, 16), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out ulong low)) return null;
            ulong high = 0;
            if (extended && !ulong.TryParse(identity.Substring(16), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out high)) return null;
            var descriptor = new FileIdDescriptor { Size = 24, Type = extended ? 2u : 0u, Low = low, High = high };
            string root = Path.GetDirectoryName(original);
            while (!string.IsNullOrEmpty(root) && !Directory.Exists(root)) root = Path.GetDirectoryName(root);
            if (string.IsNullOrEmpty(root)) root = Path.GetPathRoot(original);
            if (string.IsNullOrEmpty(root)) return null;
            try
            {
                foreach (var hint in new[] { root, mount })
                {
                    if (string.IsNullOrEmpty(hint)) continue;
                    using (var source = Open(hint))
                    {
                        Identity(source, out string actualVolume);
                        if (!string.Equals(volume, actualVolume, StringComparison.OrdinalIgnoreCase)) continue;
                        using (var file = OpenIdentity(source, descriptor))
                        {
                            if (!string.Equals(Identity(file, out actualVolume), identity, StringComparison.OrdinalIgnoreCase) ||
                                !string.Equals(volume, actualVolume, StringComparison.OrdinalIgnoreCase)) continue;
                            var resolved = FinalPath(file);
                            if (resolved != null && !IsRecyclePath(resolved)) return resolved;
                        }
                    }
                }
            }
            catch (EntryPointNotFoundException) { }
            return null;
        }
    }
}
