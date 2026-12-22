// SPDX-License-Identifier: GPL-3.0-or-later
//
// Hooks that connect UxPlay's DNS-SD layer to Android's NsdManager.

#ifndef DNSSD_ANDROID_H
#define DNSSD_ANDROID_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dnssd_android_hooks_s {
    void *cls;
    /* Publish one service. txt is DNS-SD TXT wire format (length prefixed
     * "key=value" strings). Returns 0 when the request was accepted. */
    int (*register_service)(void *cls, int service, const char *instance_name,
                            const char *service_type, unsigned short port,
                            const unsigned char *txt, int txt_len);
    void (*unregister_service)(void *cls, int service);
} dnssd_android_hooks_t;

/* Install (or clear, with NULL) the hooks. Call before dnssd_register_*. */
void dnssd_android_set_hooks(const dnssd_android_hooks_t *hooks);

#ifdef __cplusplus
}
#endif

#endif
