#ifndef SYLE_HOST_UAPI_COMMON_H
#define SYLE_HOST_UAPI_COMMON_H
/* Cross-OS host driver UAPI version, common operation IDs, and capability bits.
 * Zero libc/OS headers: shared by Linux and Windows UAPI headers and userspace tools. */

#define SYLE_HOST_UAPI_VERSION 1u

/* Common cross-OS operations (implemented by both Linux and Windows host drivers). */
#define SYLE_HOST_OP_CYCLE 0x80u

/* Platform-specific extension range starts at 0x81. */
#define SYLE_HOST_OP_PLATFORM_BASE 0x81u
#define SYLE_HOST_OP_LINUX_PCI 0x81u

/* Optional capability bits exposed by host driver UAPI surfaces. */
#define SYLE_HOST_CAP_VMX_CYCLE (1u << 0)
#define SYLE_HOST_CAP_ALLOW_NESTED (1u << 1)
#define SYLE_HOST_CAP_PCI_INVENTORY (1u << 2)

#endif /* SYLE_HOST_UAPI_COMMON_H */
