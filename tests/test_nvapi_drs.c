#include <windows.h>
#include <stdio.h>
#include <stdint.h>

#define PSTATE_ID 0x1057EB71
#define NVAPI_OK 0

typedef void* (*NvAPI_QueryInterface_t)(uint32_t offset);
typedef int (*NvAPI_Initialize_t)(void);
typedef int (*NvAPI_DRS_CreateSession_t)(void **hSession);
typedef int (*NvAPI_DRS_DestroySession_t)(void *hSession);
typedef int (*NvAPI_DRS_LoadSettings_t)(void *hSession);
typedef int (*NvAPI_DRS_CreateProfile_t)(void *hSession, void *pProfile, void **hProfile);
typedef int (*NvAPI_DRS_GetSetting_t)(void *hSession, void *hProfile, uint32_t settingId, void *pSetting);
typedef int (*NvAPI_DRS_SetSetting_t)(void *hSession, void *hProfile, void *pSetting);

#pragma pack(push, 8)
typedef struct {
    uint32_t valueLength;
    uint8_t  valueData[4096];
} NVDRS_BINARY_SETTING;

typedef struct {
    uint32_t version;
    wchar_t  settingName[2048];
    uint32_t settingId;
    uint32_t settingType;
    uint32_t settingLocation;
    uint32_t isCurrentPredefined;
    uint32_t isPredefinedValid;
    union {
        uint32_t             u32;
        NVDRS_BINARY_SETTING bin;
        wchar_t              wsz[2048];
        float                f32;
    } predefined;
    union {
        uint32_t             u32;
        NVDRS_BINARY_SETTING bin;
        wchar_t              wsz[2048];
        float                f32;
    } current;
} NVDRS_SETTING;

typedef struct {
    uint32_t version;
    wchar_t  profileName[2048];
    uint32_t gpuSupport;
    uint32_t isPredefined;
    uint32_t numOfApps;
    uint32_t numOfSettings;
} NVDRS_PROFILE;

#pragma pack(pop)

static int check(int status, const char *operation)
{
    if (status != NVAPI_OK)
        fprintf(stderr, "%s failed (%d)\n", operation, status);
    return status == NVAPI_OK;
}

int main(void)
{
    HMODULE library = LoadLibraryExW(L"nvapi64.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) {
        if (GetLastError() == ERROR_MOD_NOT_FOUND)
            return 77;
        return 1;
    }
    NvAPI_QueryInterface_t query = (NvAPI_QueryInterface_t)GetProcAddress(library, "nvapi_QueryInterface");
    if (!query) {
        FreeLibrary(library);
        return 1;
    }
    NvAPI_Initialize_t init = (NvAPI_Initialize_t)query(0x0150E828);
    NvAPI_DRS_CreateSession_t create = (NvAPI_DRS_CreateSession_t)query(0x0694D52E);
    NvAPI_DRS_DestroySession_t destroy = (NvAPI_DRS_DestroySession_t)query(0xDAD9CFF8);
    NvAPI_DRS_LoadSettings_t load = (NvAPI_DRS_LoadSettings_t)query(0x375DBD6B);
    NvAPI_DRS_CreateProfile_t create_profile = (NvAPI_DRS_CreateProfile_t)query(0xCC176068);
    NvAPI_DRS_GetSetting_t get = (NvAPI_DRS_GetSetting_t)query(0x73BF8338);
    NvAPI_DRS_SetSetting_t set = (NvAPI_DRS_SetSetting_t)query(0x577DD202);
    int result = 1;
    void *session = NULL;
    void *profile = NULL;

    if (!init || !create || !destroy || !load || !create_profile || !get || !set) {
        fputs("Required NVAPI functions are missing\n", stderr);
        goto done;
    }
    if (!check(init(), "NvAPI_Initialize") ||
        !check(create(&session), "CreateSession") ||
        !check(load(session), "LoadSettings"))
        goto done;

    NVDRS_PROFILE info = { .version = sizeof(info) | (1u << 16), .gpuSupport = 7 };
    swprintf(info.profileName, 2048, L"mpv AC-4 DRS test %lu", (unsigned long)GetCurrentProcessId());
    if (!check(create_profile(session, &info, &profile), "CreateProfile") || !profile)
        goto done;

    NVDRS_SETTING setting = { .version = sizeof(setting) | (1u << 16), .settingId = PSTATE_ID };
    setting.current.u32 = 1;
    if (!check(set(session, profile, &setting), "SetSetting"))
        goto done;
    NVDRS_SETTING observed = { .version = sizeof(observed) | (1u << 16) };
    if (!check(get(session, profile, PSTATE_ID, &observed), "GetSetting"))
        goto done;
    if (observed.current.u32 != setting.current.u32) {
        fprintf(stderr, "P-state readback was %u\n", observed.current.u32);
        goto done;
    }
    result = 0;

done:
    // Destroy the isolated DRS session without saving its temporary profile.
    if (session && !check(destroy(session), "DestroySession"))
        result = 1;
    FreeLibrary(library);
    if (!result)
        puts("PASS: P-state setting round-tripped in a temporary DRS session");
    return result;
}
