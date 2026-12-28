// SPDX-License-Identifier: GPL-2.0-only
// Lettura sola del driver batteria: le unita' relative non diventano watt.
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace HabumiDiagnostics
{
    public sealed class BatterySample
    {
        public int Index;
        public uint Tag;
        public uint Capabilities;
        public bool RelativeUnits;
        public bool PowerOnline;
        public bool Discharging;
        public bool Charging;
        public uint RemainingCapacity;
        public uint FullChargedCapacity;
        public uint Voltage;
        public int Rate;
        public double? DischargeWatts;
    }

    public static class BatteryReader
    {
        [StructLayout(LayoutKind.Sequential)]
        private struct DeviceInterface
        {
            public uint Size;
            public Guid ClassGuid;
            public uint Flags;
            public IntPtr Reserved;
        }
        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr SetupDiGetClassDevsW(ref Guid guid, IntPtr enumerator, IntPtr parent, uint flags);
        [DllImport("setupapi.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiEnumDeviceInterfaces(IntPtr set, IntPtr device, ref Guid guid, uint index, ref DeviceInterface data);
        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiGetDeviceInterfaceDetailW(IntPtr set, ref DeviceInterface data, IntPtr detail, uint size, out uint required, IntPtr device);
        [DllImport("setupapi.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern SafeFileHandle CreateFileW(string path, uint access, uint share, IntPtr security, uint creation, uint flags, IntPtr template);
        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DeviceIoControl(SafeFileHandle file, uint code, [In] byte[] input, uint inputSize, [Out] byte[] output, uint outputSize, out uint returned, IntPtr overlapped);

        private static byte[] Query(SafeFileHandle file, uint code, byte[] input, int size)
        {
            byte[] output = new byte[size];
            uint returned;
            if (!DeviceIoControl(file, code, input, (uint)input.Length, output, (uint)size, out returned, IntPtr.Zero))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "Battery query failed.");
            if (returned < size) throw new InvalidOperationException("Incomplete battery query result.");
            return output;
        }

        public static BatterySample[] Read()
        {
            Guid guid = new Guid("72631e54-78a4-11d0-bcf7-00aa00b7b32a");
            IntPtr set = SetupDiGetClassDevsW(ref guid, IntPtr.Zero, IntPtr.Zero, 0x12);
            if (set == new IntPtr(-1)) throw new Win32Exception(Marshal.GetLastWin32Error());
            List<BatterySample> results = new List<BatterySample>();
            try
            {
                for (uint index = 0; index < 16; index++)
                {
                    DeviceInterface data = new DeviceInterface();
                    data.Size = (uint)Marshal.SizeOf(typeof(DeviceInterface));
                    if (!SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref guid, index, ref data))
                    {
                        int error = Marshal.GetLastWin32Error();
                        if (error == 259) break;
                        throw new Win32Exception(error);
                    }
                    uint required;
                    SetupDiGetDeviceInterfaceDetailW(set, ref data, IntPtr.Zero, 0, out required, IntPtr.Zero);
                    if (required < 8) throw new InvalidOperationException("Invalid battery device path size.");
                    IntPtr detail = Marshal.AllocHGlobal(checked((int)required));
                    try
                    {
                        // WCHAR DevicePath inizia a offset 4; cbSize dipende dall'ABI.
                        Marshal.WriteInt32(detail, IntPtr.Size == 8 ? 8 : 6);
                        if (!SetupDiGetDeviceInterfaceDetailW(set, ref data, detail, required, out required, IntPtr.Zero))
                            throw new Win32Exception(Marshal.GetLastWin32Error());
                        string path = Marshal.PtrToStringUni(IntPtr.Add(detail, 4));
                        using (SafeFileHandle file = CreateFileW(path, 0x80000000, 3, IntPtr.Zero, 3, 0x80, IntPtr.Zero))
                        {
                            if (file.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
                            byte[] tag = Query(file, 0x294040, new byte[4], 4);
                            if (BitConverter.ToUInt32(tag, 0) == 0) continue;
                            byte[] infoRequest = new byte[12];
                            Array.Copy(tag, infoRequest, 4);
                            byte[] info = Query(file, 0x294044, infoRequest, 36);
                            byte[] statusRequest = new byte[20];
                            Array.Copy(tag, statusRequest, 4);
                            Array.Copy(BitConverter.GetBytes(uint.MaxValue), 0, statusRequest, 16, 4);
                            byte[] status = Query(file, 0x29404c, statusRequest, 16);
                            uint capabilities = BitConverter.ToUInt32(info, 0);
                            uint state = BitConverter.ToUInt32(status, 0);
                            int rate = BitConverter.ToInt32(status, 12);
                            BatterySample sample = new BatterySample();
                            sample.Index = (int)index;
                            sample.Tag = BitConverter.ToUInt32(tag, 0);
                            sample.Capabilities = capabilities;
                            sample.RelativeUnits = (capabilities & 0x40000000) != 0;
                            sample.PowerOnline = (state & 1) != 0;
                            sample.Discharging = (state & 2) != 0;
                            sample.Charging = (state & 4) != 0;
                            sample.RemainingCapacity = BitConverter.ToUInt32(status, 4);
                            sample.FullChargedCapacity = BitConverter.ToUInt32(info, 16);
                            sample.Voltage = BitConverter.ToUInt32(status, 8);
                            sample.Rate = rate;
                            if (!sample.RelativeUnits && !sample.PowerOnline && sample.Discharging && !sample.Charging && rate < 0 && rate != int.MinValue)
                                sample.DischargeWatts = -(double)rate / 1000;
                            results.Add(sample);
                        }
                    }
                    finally { Marshal.FreeHGlobal(detail); }
                }
            }
            finally { SetupDiDestroyDeviceInfoList(set); }
            return results.ToArray();
        }
    }
}
