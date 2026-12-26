// The game talks to the server's API through .NET's HttpClient, and Unity's TLS checks the certificate against the
// system's root certificates, which lack Let's Encrypt's even on 9.00. If that fails for the selected community server,
// the same check runs once more against the bundled roots. The host name, dates and signatures are checked as always, and
// other hosts aren't affected.

#include "https.h"

#include <string.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"
#include "roots.h"

#define RVA_VALIDATE 0x22B14F0         // Mono.Unity.UnityTlsProvider.ValidateCertificate
#define RVA_CERT_FROM_BYTES 0x1E43B20  // X509Certificate(byte[]): the constructor has overloads

#define X509_NAMESPACE "System.Security.Cryptography.X509Certificates"

#define AT(obj, offset, type) (*(type *)((uint8_t *)(obj) + (offset)))

static const BtConfig *g_config;
static uint32_t g_roots; // GC handle of an X509CertificateCollection, kept until the game closes

static bool (*orig_validate)(void *, void *, Il2CppString *, bool, void *, bool, void **, int32_t *, int32_t *,
                             const MethodInfo *);

static void set_ref(void *obj, size_t offset, void *value)
{
    void **field = &AT(obj, offset, void *);
    if (il2cpp.gc_wbarrier_set_field)
        il2cpp.gc_wbarrier_set_field(obj, field, value);
    else
        *field = value;
}

static Il2CppObject *make_roots(void)
{
    char err[256] = "";
    Il2CppClass *list_class = bridge_find_class(NULL, X509_NAMESPACE, "X509CertificateCollection");
    Il2CppClass *cert_class = bridge_find_class(NULL, X509_NAMESPACE, "X509Certificate");
    Il2CppClass *byte_class = bridge_find_class(NULL, "System", "Byte");
    const MethodInfo *list_ctor = list_class ? il2cpp.class_get_method_from_name(list_class, ".ctor", 0) : NULL;
    const MethodInfo *cert_ctor = bridge_find_method_rva(NULL, X509_NAMESPACE, "X509Certificate", RVA_CERT_FROM_BYTES);
    const MethodInfo *add = bridge_find_method(NULL, "System.Collections", "ArrayList", "Add", 1);
    Il2CppObject *list = list_ctor && cert_class && cert_ctor && byte_class && add ? il2cpp.object_new(list_class) : NULL;
    if (!list) {
        LOG("https: certificate classes not found");
        return NULL;
    }
    bridge_invoke(list_ctor, list, NULL, err, sizeof(err));
    void *items = err[0] ? NULL : AT(list, 0x10, void *); // CollectionBase._list
    int count = 0;
    for (size_t i = 0; items && i < sizeof(k_embedded_roots) / sizeof(k_embedded_roots[0]); i++) {
        const size_t len = strlen(k_embedded_roots[i].pem);
        Il2CppArray *bytes = il2cpp.array_new(byte_class, len);
        Il2CppObject *cert = il2cpp.object_new(cert_class);
        memcpy(bridge_array_data(bytes), k_embedded_roots[i].pem, len);
        void *cert_args[1] = {bytes}, *add_args[1] = {cert};
        bridge_invoke(cert_ctor, cert, cert_args, err, sizeof(err));
        if (!err[0])
            bridge_invoke(add, items, add_args, err, sizeof(err));
        if (err[0])
            LOG("https: root %s: %s", k_embedded_roots[i].name, err);
        else
            count++;
    }
    return count ? list : NULL;
}

// The server's certificates as Unity's TLS holds them (X509ChainImplUnityTls.nativeCertificateChain), or NULL.
static uint64_t *native_chain(void *chain)
{
    void *impl = chain ? AT(chain, 0x10, void *) : NULL;
    return impl && strcmp(il2cpp.class_get_name(bridge_object_class(impl)), "X509ChainImplUnityTls") == 0
               ? &AT(impl, 0x18, uint64_t)
               : NULL;
}

// Runs on a network thread. validator: ChainValidationHelper; errors: SslPolicyErrors.
static bool hook_validate(void *self, void *validator, Il2CppString *target, bool server_mode, void *certificates,
                          bool wants_chain, void **chain, int32_t *errors, int32_t *status, const MethodInfo *mi)
{
    char host[256] = "";
    if (target)
        bridge_string_utf8(target, host, sizeof(host));
    void *settings = validator ? AT(validator, 0x18, void *) : NULL;
    uint64_t *native = chain ? native_chain(*chain) : NULL;
    const uint64_t received = native ? *native : 0;
    const bool ours = !server_mode && settings && native && errors && config_https_host(g_config, host);
    const int32_t errors_before = ours ? *errors : 0;

    if (orig_validate(self, validator, target, server_mode, certificates, wants_chain, chain, errors, status, mi))
        return true;
    // TrustAnchors (0x30): the roots to use instead of the firmware's.
    if (!ours || AT(settings, 0x30, void *) || !(native = native_chain(*chain)))
        return false;
    if (!g_roots) {
        Il2CppObject *made = make_roots();
        if (!made)
            return false;
        g_roots = il2cpp.gchandle_new(made, false); // two threads at once: one list too many, harmless
    }
    const int32_t errors_first = *errors;
    *native = received; // the failed check left its own list here
    *errors = errors_before;
    set_ref(settings, 0x30, il2cpp.gchandle_get_target(g_roots));
    const bool ok = orig_validate(self, validator, target, server_mode, certificates, wants_chain, chain, errors, status, mi);
    set_ref(settings, 0x30, NULL);
    LOG("https: %s: not trusted by the firmware (errors %d); with the bundled roots: %s (errors %d)", host, errors_first,
        ok ? "trusted" : "refused", *errors);
    return ok;
}

bool https_install(const BtConfig *config)
{
    g_config = config;
    return hook_install("UnityTlsProvider.ValidateCertificate", il2cpp_module.base + RVA_VALIDATE, (void *)hook_validate,
                        (void **)&orig_validate);
}
