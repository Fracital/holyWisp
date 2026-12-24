/*
 * Reorganized C11 PluginSecurity / LocalUserSecurity permission mapping and
 * capability gates from RobloxStudioBeta.exe (PE32 i386, ImageBase 0x00400000).
 */

#include "plugins_types.h"

/* External Qt5 helpers anchored to verified IDA VAs in sub_7B38A0 (0x007b38a0). */
extern void rbx_qjson_value_ctor_cstr(rbx_qjson_value_t *self, const char *value); /* VA 0x0350ea64 QJsonValue::QJsonValue(const char *) */
extern void rbx_qjson_object_insert(void *json_obj, const rbx_qstring_t *key,
                                    const rbx_qjson_value_t *val); /* VA 0x0350ea48 QJsonObject::insert */
extern void rbx_qjson_value_destroy(rbx_qjson_value_t *self); /* VA 0x0350ea58 QJsonValue::~QJsonValue */
extern void rbx_qstring_destroy(rbx_qstring_t *s); /* VA 0x0350ec3c QString::~QString */

/*
 * RBX::Security::Permissions name mapping observed in sub_7B38A0 (0x007b38a0).
 * Exact strings in .rdata:
 *   0: "None"                  (0x03e31f18)
 *   1: "PluginSecurity"        (0x03e332f8)
 *   3: "LocalUserSecurity"     (0x03e33320)
 *   4: "WritePlayerSecurity"   (0x03e33334)
 *   5: "RobloxScriptSecurity"  (0x03e33308)
 *   6: "RobloxSecurity"        (0x03e33348)
 *   7: "NotAccessibleSecurity" (0x03e33358)
 *   *: "UnknownSecurity"       (0x03e33370)
 */
const char *rbx_security_permission_name(int32_t perm) {
    switch (perm) {
    case RBX_SEC_NONE:
        return "None";
    case RBX_SEC_PLUGIN:
        return "PluginSecurity";
    case RBX_SEC_LOCAL_USER:
        return "LocalUserSecurity";
    case RBX_SEC_WRITE_PLAYER:
        return "WritePlayerSecurity";
    case RBX_SEC_ROBLOX_SCRIPT:
        return "RobloxScriptSecurity";
    case RBX_SEC_ROBLOX:
        return "RobloxSecurity";
    case RBX_SEC_NOT_ACCESSIBLE:
        return "NotAccessibleSecurity";
    default:
        return "UnknownSecurity";
    }
}

/*
 * Security permission serializer (VA 0x007b38a0, 281 bytes).
 * Constructs a QJsonValue from the permission string name, inserts it into
 * `json_obj` under `key` when `json_obj != NULL`, destroys the temporary
 * QJsonValue, then destroys the QString key.
 */
void rbx_security_permission_to_json(int32_t perm, void *json_obj, rbx_qstring_t key) {
    if (json_obj != NULL) {
        rbx_qjson_value_t val;
        const char *label = rbx_security_permission_name(perm);
        rbx_qjson_value_ctor_cstr(&val, label);
        rbx_qjson_object_insert(json_obj, &key, &val);
        rbx_qjson_value_destroy(&val);
    }
    rbx_qstring_destroy(&key);
}

/*
 * Capability gate helper for PluginSecurity (1) / LocalUserSecurity (3).
 * Returns 1 when caller_perm satisfies required_perm, 0 otherwise.
 */
int rbx_security_check_plugin_capability(int32_t caller_perm, int32_t required_perm) {
    if (required_perm == RBX_SEC_NONE) {
        return 1;
    }
    if (required_perm == RBX_SEC_NOT_ACCESSIBLE) {
        return 0;
    }
    if (caller_perm == RBX_SEC_ROBLOX || caller_perm == RBX_SEC_ROBLOX_SCRIPT) {
        return 1;
    }
    if (required_perm == RBX_SEC_PLUGIN) {
        return (caller_perm == RBX_SEC_PLUGIN || caller_perm == RBX_SEC_LOCAL_USER) ? 1 : 0;
    }
    return (caller_perm >= required_perm) ? 1 : 0;
}
