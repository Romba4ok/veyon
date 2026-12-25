#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <cstdio>
#include <string>

int main()
{
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	MFStartup(MF_VERSION, MFSTARTUP_LITE);
	MFT_REGISTER_TYPE_INFO out{MFMediaType_Video, MFVideoFormat_H264};
	IMFActivate** act = nullptr;
	UINT32 n = 0;
	HRESULT r = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &out, &act, &n);
	printf("MFTEnumEx hw: hr=0x%08lx, найдено %u\n", r, n);
	for (UINT32 i = 0; i < n; ++i)
	{
		WCHAR* name = nullptr;
		UINT32 len = 0;
		act[i]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len);
		UINT32 async = 0;
		act[i]->GetUINT32(MF_TRANSFORM_ASYNC, &async);
		wprintf(L"  %u: %s (async=%u)\n", i, name ? name : L"?", async);
		CoTaskMemFree(name);
		act[i]->Release();
	}
	CoTaskMemFree(act);
	return 0;
}
