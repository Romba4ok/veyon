"""Захват звука всех процессов, кроме нашего (WASAPI process loopback, Windows 11 и Windows 10 с 20348).
Обычный loopback берёт звук у устройства вывода и на части драйверов глохнет вместе с его громкостью и «Без звука».
Process loopback снимает звук приложений до устройства, поэтому колонки ПК можно глушить, а на доску звук идёт."""
import ctypes, threading
from ctypes import POINTER, Structure, byref, c_int, c_longlong, c_void_p, wintypes

import comtypes
from comtypes import COMMETHOD, GUID, HRESULT, COMObject, IUnknown

RATE, CHANNELS = 48000, 2  # формат на выходе: s16le, 48 кГц, стерео (в process loopback формат задаём сами)


class WAVEFORMATEX(Structure):
    _pack_ = 1
    _fields_ = [("wFormatTag", wintypes.WORD), ("nChannels", wintypes.WORD), ("nSamplesPerSec", wintypes.DWORD),
                ("nAvgBytesPerSec", wintypes.DWORD), ("nBlockAlign", wintypes.WORD), ("wBitsPerSample", wintypes.WORD),
                ("cbSize", wintypes.WORD)]


class PROPVARIANT_BLOB(Structure):
    _fields_ = [("vt", wintypes.WORD), ("r1", wintypes.WORD), ("r2", wintypes.WORD), ("r3", wintypes.WORD),
                ("cbSize", wintypes.ULONG), ("pBlobData", c_void_p)]


class ACTIVATION_PARAMS(Structure):  # AUDIOCLIENT_ACTIVATION_PARAMS для PROCESS_LOOPBACK
    _fields_ = [("ActivationType", wintypes.DWORD), ("TargetProcessId", wintypes.DWORD), ("ProcessLoopbackMode", wintypes.DWORD)]


class IAudioClient(IUnknown):
    _iid_ = GUID("{1CB9AD4C-DBFA-4c32-B178-C2F568A703B2}")
    _methods_ = (
        COMMETHOD([], HRESULT, "Initialize", (["in"], c_int, "ShareMode"), (["in"], wintypes.DWORD, "StreamFlags"),
                  (["in"], c_longlong, "hnsBufferDuration"), (["in"], c_longlong, "hnsPeriodicity"),
                  (["in"], POINTER(WAVEFORMATEX), "pFormat"), (["in"], c_void_p, "AudioSessionGuid")),
        COMMETHOD([], HRESULT, "GetBufferSize", (["out"], POINTER(wintypes.UINT), "n")),
        COMMETHOD([], HRESULT, "GetStreamLatency", (["out"], POINTER(c_longlong), "l")),
        COMMETHOD([], HRESULT, "GetCurrentPadding", (["out"], POINTER(wintypes.UINT), "n")),
        COMMETHOD([], HRESULT, "IsFormatSupported", (["in"], c_int, "ShareMode"), (["in"], POINTER(WAVEFORMATEX), "f"),
                  (["out"], POINTER(c_void_p), "closest")),
        COMMETHOD([], HRESULT, "GetMixFormat", (["out"], POINTER(c_void_p), "f")),
        COMMETHOD([], HRESULT, "GetDevicePeriod", (["out"], POINTER(c_longlong), "d"), (["out"], POINTER(c_longlong), "m")),
        COMMETHOD([], HRESULT, "Start"),
        COMMETHOD([], HRESULT, "Stop"),
        COMMETHOD([], HRESULT, "Reset"),
        COMMETHOD([], HRESULT, "SetEventHandle", (["in"], wintypes.HANDLE, "h")),
        COMMETHOD([], HRESULT, "GetService", (["in"], POINTER(GUID), "riid"), (["out"], POINTER(POINTER(IUnknown)), "ppv")),
    )


class IAudioCaptureClient(IUnknown):
    _iid_ = GUID("{C8ADBD64-E71E-48a0-A4DE-185C395CD317}")
    _methods_ = (
        COMMETHOD([], HRESULT, "GetBuffer", (["out"], POINTER(c_void_p), "data"), (["out"], POINTER(wintypes.UINT), "frames"),
                  (["out"], POINTER(wintypes.DWORD), "flags"), (["out"], POINTER(ctypes.c_uint64), "devpos"),
                  (["out"], POINTER(ctypes.c_uint64), "qpc")),
        COMMETHOD([], HRESULT, "ReleaseBuffer", (["in"], wintypes.UINT, "frames")),
        COMMETHOD([], HRESULT, "GetNextPacketSize", (["out"], POINTER(wintypes.UINT), "n")),
    )


class IActivateAudioInterfaceAsyncOperation(IUnknown):
    _iid_ = GUID("{72A22D78-CDE4-431D-B8CC-843A71199B6D}")
    _methods_ = (
        COMMETHOD([], HRESULT, "GetActivateResult", (["out"], POINTER(HRESULT), "result"),
                  (["out"], POINTER(POINTER(IUnknown)), "iface")),
    )


class IActivateAudioInterfaceCompletionHandler(IUnknown):
    _iid_ = GUID("{41D949AB-9862-444A-80F6-C261334DA5EB}")
    _methods_ = (
        COMMETHOD([], HRESULT, "ActivateCompleted", (["in"], POINTER(IActivateAudioInterfaceAsyncOperation), "op")),
    )


class IAgileObject(IUnknown):
    _iid_ = GUID("{94ea2b94-e9cc-49e0-c0ff-ee64ca8f5b90}")
    _methods_ = ()


class Handler(COMObject):
    _com_interfaces_ = [IActivateAudioInterfaceCompletionHandler, IAgileObject]

    def __init__(self, done):
        super().__init__()
        self.done = done

    def ActivateCompleted(self, op):
        self.done.set()
        return 0


AUDCLNT_STREAMFLAGS = 0x00020000 | 0x00040000 | 0x80000000 | 0x08000000  # LOOPBACK | EVENTCALLBACK | AUTOCONVERTPCM | SRC_DEFAULT_QUALITY
k32 = ctypes.windll.kernel32
k32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
k32.CreateEventW.restype = wintypes.HANDLE


class ProcessLoopback:
    """Снимает звук всех процессов, кроме дерева exclude_pid, и отдаёт PCM s16le 48k стерео в on_data(bytes)."""

    def __init__(self, exclude_pid, on_data):
        self.on_data, self.pid = on_data, exclude_pid
        self.ready, self.error = threading.Event(), None
        self.stop_flag = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()
        self.ready.wait(5)

    @property
    def ok(self):
        return self.ready.is_set() and self.error is None

    def stop(self):
        self.stop_flag.set()

    def _run(self):
        try:
            comtypes.CoInitializeEx(comtypes.COINIT_MULTITHREADED)
            client = self._activate()
            fmt = WAVEFORMATEX(1, CHANNELS, RATE, RATE * CHANNELS * 2, CHANNELS * 2, 16, 0)
            event = k32.CreateEventW(None, False, False, None)
            client.Initialize(0, AUDCLNT_STREAMFLAGS, 2000000, 0, byref(fmt), None)
            client.SetEventHandle(event)
            cap = client.GetService(byref(IAudioCaptureClient._iid_)).QueryInterface(IAudioCaptureClient)
            client.Start()
        except Exception as e:
            self.error = e
            self.ready.set()
            return
        self.ready.set()
        try:
            while not self.stop_flag.is_set():
                k32.WaitForSingleObject(event, 100)
                while cap.GetNextPacketSize():
                    data, frames, flags, _, _ = cap.GetBuffer()
                    n = frames * CHANNELS * 2
                    self.on_data(bytes(n) if flags & 2 else ctypes.string_at(data, n))  # 2 = SILENT
                    cap.ReleaseBuffer(frames)
        except Exception as e:
            self.error = e
        finally:
            try:
                client.Stop()
            except Exception:
                pass

    def _activate(self):
        params = ACTIVATION_PARAMS(1, self.pid, 1)  # 1 = PROCESS_LOOPBACK, режим 1 = EXCLUDE_TARGET_PROCESS_TREE
        pv = PROPVARIANT_BLOB(65, 0, 0, 0, ctypes.sizeof(params), ctypes.cast(byref(params), c_void_p))  # 65 = VT_BLOB
        done = threading.Event()
        handler = Handler(done)
        op = POINTER(IActivateAudioInterfaceAsyncOperation)()
        fn = ctypes.windll.Mmdevapi.ActivateAudioInterfaceAsync
        fn.restype = HRESULT
        fn.argtypes = [wintypes.LPCWSTR, POINTER(GUID), POINTER(PROPVARIANT_BLOB), c_void_p,
                       POINTER(POINTER(IActivateAudioInterfaceAsyncOperation))]
        hp = handler.QueryInterface(IActivateAudioInterfaceCompletionHandler)
        fn("VAD\\Process_Loopback", byref(IAudioClient._iid_), byref(pv), ctypes.cast(hp, c_void_p), byref(op))
        if not done.wait(5):
            raise TimeoutError("ActivateAudioInterfaceAsync не ответил")
        result, unk = op.GetActivateResult()
        if result < 0:
            raise OSError(f"активация process loopback: 0x{result & 0xFFFFFFFF:08X}")
        return unk.QueryInterface(IAudioClient)
