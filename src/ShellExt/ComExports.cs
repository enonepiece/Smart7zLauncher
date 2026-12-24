using System;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.Marshalling;

namespace Smart7zShellExt;

public static class ComExports
{
    internal static readonly Guid RootCommandClsid = new("7A4C9E21-5B8D-4F12-9C3A-8D1E6F2B4A01");
    internal static readonly StrategyBasedComWrappers Wrappers = new();

    [UnmanagedCallersOnly(EntryPoint = "DllGetClassObject")]
    public static unsafe int DllGetClassObject(Guid* rclsid, Guid* riid, IntPtr* ppv)
    {
        if (rclsid == null || riid == null || ppv == null)
            return HResults.E_POINTER;

        *ppv = IntPtr.Zero;

        if (*rclsid != RootCommandClsid)
            return HResults.CLASS_E_CLASSNOTAVAILABLE;

        try
        {
            var factory = new Smart7zClassFactory();
            IntPtr pUnk = Wrappers.GetOrCreateComInterfaceForObject(factory, CreateComInterfaceFlags.None);

            Guid requested = *riid;
            int hr = Marshal.QueryInterface(pUnk, ref requested, out IntPtr pRequested);
            Marshal.Release(pUnk);

            if (hr != HResults.S_OK)
                return hr;

            *ppv = pRequested;
            return HResults.S_OK;
        }
        catch
        {
            return HResults.E_FAIL;
        }
    }

    [UnmanagedCallersOnly(EntryPoint = "DllCanUnloadNow")]
    public static int DllCanUnloadNow()
    {
        // Keep loaded to avoid Native AOT runtime teardown issues inside explorer.exe
        return HResults.S_FALSE;
    }
}
