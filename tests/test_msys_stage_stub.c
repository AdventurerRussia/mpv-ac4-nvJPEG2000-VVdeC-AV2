/* Stand-in for bash.exe in the isolated MSYS staging concurrency test. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    const char *root = getenv("MPV_AC4_TEST_STAGE_ROOT");
    char path[4096];
    if (!root || argc < 2)
        return 2;
    if (strcmp(argv[argc - 1], "owner") == 0) {
        snprintf(path, sizeof(path), "%s\\ready", root);
        FILE *marker = fopen(path, "wb");
        if (!marker)
            return 3;
        fclose(marker);
        Sleep(4000);
        return 0;
    }
    if (strcmp(argv[argc - 1], "follower") == 0) {
        Sleep(5000);
        snprintf(path, sizeof(path), "%s\\msys64\\ucrt64\\lib\\gcc\\x86_64-w64-mingw32\\1\\libgmp-10.dll", root);
        return GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES ? 7 : 0;
    }
    return 4;
}
