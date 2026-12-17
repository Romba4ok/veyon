"""Переключение устройства вывода Windows на виртуальный кабель (VB-Cable, устройство «CABLE Input»).
Пока идёт трансляция, звук ПК играет в кабель: колонок не слышно, ползунок громкости Windows работает,
а мы снимаем звук с кабеля. Прежнее устройство возвращается после трансляции."""
import warnings

import comtypes
from comtypes import COMMETHOD, GUID, HRESULT, IUnknown
from ctypes import c_int, c_wchar_p
from pycaw.pycaw import AudioUtilities

warnings.filterwarnings("ignore", module="pycaw")
CABLE = "CABLE Input"  # так называется устройство вывода VB-Cable; "CABLE Output" - его запись, нам не нужна


class IPolicyConfig(IUnknown):  # недокументированный интерфейс Windows 7-11, им пользуются все переключатели звука
    _iid_ = GUID("{F8679F50-850A-41CF-9C72-430F290290C8}")
    _methods_ = tuple(COMMETHOD([], HRESULT, f"_unused{i}") for i in range(10)) + (
        COMMETHOD([], HRESULT, "SetDefaultEndpoint", (["in"], c_wchar_p, "deviceId"), (["in"], c_int, "role")),
    )


def find_cable():
    """Активное устройство вывода VB-Cable или None."""
    comtypes.CoInitialize()
    for d in AudioUtilities.GetAllDevices():
        if d.id.startswith("{0.0.0") and str(d.state).endswith("Active") and (d.FriendlyName or "").startswith(CABLE):
            return d
    return None


def default_id():
    comtypes.CoInitialize()
    return AudioUtilities.GetSpeakers().id


def set_default(device_id):
    """Делает устройство вывода основным для всех ролей (консоль, мультимедиа, связь)."""
    comtypes.CoInitialize()
    policy = comtypes.CoCreateInstance(GUID("{870af99c-171d-4f9e-af0d-e63df40c2bc9}"), IPolicyConfig, comtypes.CLSCTX_ALL)
    for role in (0, 1, 2):
        policy.SetDefaultEndpoint(device_id, role)
