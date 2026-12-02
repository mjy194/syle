#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "uapi.h"
int main(int argc, char **argv)
{
    struct syle_vmx_result r = {0};
    DWORD bytes = 0;
    HANDLE device;
    BOOL ok;
    if (argc != 2 || strcmp(argv[1], "cycle")) { fprintf(stderr, "usage: %s cycle\n", argv[0]); return 2; }
    device = CreateFileA("\\\\.\\SyleVmx", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (device == INVALID_HANDLE_VALUE) { fprintf(stderr, "CreateFile: %lu\n", GetLastError()); return 1; }
    ok = DeviceIoControl(device, IOCTL_SYLE_CYCLE, NULL, 0, &r, sizeof(r), &bytes, NULL);
    if (!ok) fprintf(stderr, "DeviceIoControl: %lu\n", GetLastError());
    CloseHandle(device);
    if (!ok || bytes != sizeof(r)) return 1;
    printf("abi=%u cpu=%u step=%u error=%u instruction_status=%u basic=%llx\n",
           r.abi, r.cpu, r.step, r.error, r.instruction_status, r.basic);
    return r.abi != SYLE_HOST_ABI || r.error || r.step != SYLE_STEP_DONE;
}
