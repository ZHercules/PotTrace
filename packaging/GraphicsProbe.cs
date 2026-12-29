// Windows PowerShell 5.1. No WARP fallback, player launch, frame access or registry writes.
using System;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;
using System.Threading;

namespace PotTrace.Compatibility
{
    public static class GraphicsProbe
    {
        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        [DllImport("d3d11.dll")]
        private static extern int D3D11CreateDevice(IntPtr adapter, uint driverType, IntPtr software,
            uint flags, IntPtr levels, uint count, uint sdk, out IntPtr device, out uint level, out IntPtr context);

        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        [DllImport("d3d9.dll")]
        private static extern int Direct3DCreate9Ex(uint sdk, out IntPtr d3d);

        public static string Check(bool modern)
        {
            IntPtr device = IntPtr.Zero, context = IntPtr.Zero;
            try
            {
                uint level = 0;
                int hr = modern ? D3D11CreateDevice(IntPtr.Zero, 1, IntPtr.Zero, 0x20, IntPtr.Zero, 0, 7,
                    out device, out level, out context) : Direct3DCreate9Ex(32, out device);
                if (hr < 0 || device == IntPtr.Zero) return "HRESULT 0x" + hr.ToString("X8");
                return modern ? "D3D11 FL " + (level >> 12) + "." + ((level >> 8) & 15) : "D3D9Ex";
            }
            finally
            {
                if (context != IntPtr.Zero) Marshal.Release(context);
                if (device != IntPtr.Zero) Marshal.Release(device);
            }
        }

        // FaceChannel.h has a 52-byte public status prefix and an API tag in its final DWORD.
        // Only report a live renderer if the same bound surface actually presents a new frame.
        public static int Observe(int pid, long created)
        {
            const long tag = 16664 + 384 * 384 * 7 + 4 * 468 * 8 + 16 + 616 + 8 + 136 - 4;
            var name = string.Format(System.Globalization.CultureInfo.InvariantCulture,
                @"Local\PotTrace.Face8.{0}.{1}", pid, created);
            using (var memory = MemoryMappedFile.OpenExisting(name, MemoryMappedFileRights.Read))
            using (var status = memory.CreateViewAccessor(0, 52, MemoryMappedFileAccess.Read))
            using (var api = memory.CreateViewAccessor(tag, 4, MemoryMappedFileAccess.Read))
            {
                long surface = status.ReadInt64(24);
                if (status.ReadInt64(0) != created || surface == 0 || status.ReadInt32(44) != 1) return 0;
                int count = status.ReadInt32(48);
                for (int i = 0; i < 8; i++)
                {
                    Thread.Sleep(25);
                    if (status.ReadInt64(24) != surface || status.ReadInt32(44) != 1) return 0;
                    if (count != status.ReadInt32(48)) return api.ReadInt32(0);
                }
                return 0;
            }
        }
    }
}
