#pragma once

// Forced include for the pinned LevelDB target only. The Windows environment
// uses desktop spellings that are hidden by WINAPI_FAMILY_APP. Keep the
// AppContainer partition and the existing LevelDB disk format/locking code.
#include <windows.h>
#include <fileapifromapp.h>

inline HANDLE WINAPI PerlinLevelDbCreateFileW(LPCWSTR name, DWORD access,
                                              DWORD share, LPSECURITY_ATTRIBUTES security,
                                              DWORD disposition, DWORD attributes,
                                              HANDLE templateFile) {
    CREATEFILE2_EXTENDED_PARAMETERS params{};
    params.dwSize = sizeof(params);
    // The pinned environment passes FILE_ATTRIBUTE_NORMAL or READONLY.
    // Preserve the other documented CreateFile flags as separate fields.
    params.dwFileAttributes = attributes & 0x0000ffffu;
    params.dwFileFlags = attributes & 0xfff00000u;
    if ((attributes & SECURITY_SQOS_PRESENT) != 0) {
        params.dwSecurityQosFlags = attributes & SECURITY_VALID_SQOS_FLAGS;
        params.dwFileFlags &= ~SECURITY_SQOS_PRESENT;
    }
    params.lpSecurityAttributes = security;
    params.hTemplateFile = templateFile;
    return ::CreateFile2(name, access, share, disposition, &params);
}

inline BOOL WINAPI PerlinLevelDbMoveFileW(LPCWSTR from, LPCWSTR to) {
    // No replace flag: the original LevelDB code expects an existing target
    // to fail here, then attempts its atomic replacement fallback.
    return ::MoveFileFromAppW(from, to);
}

inline BOOL WINAPI PerlinLevelDbReplaceFileW(LPCWSTR replaced, LPCWSTR replacement,
                                             LPCWSTR backup, DWORD flags,
                                             LPVOID exclude, LPVOID reserved) {
    return ::ReplaceFileFromAppW(replaced, replacement, backup, flags, exclude, reserved);
}

#define CreateFileW PerlinLevelDbCreateFileW
#define MoveFileW PerlinLevelDbMoveFileW
#define ReplaceFileW PerlinLevelDbReplaceFileW
