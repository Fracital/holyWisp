#ifndef HW_LUAU_VM_H
#define HW_LUAU_VM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct LuauVM LuauVM;

/* Create and destroy a Luau VM instance. */
LuauVM *luau_vm_new(void);
void luau_vm_free(LuauVM *vm);

/* Load a Luau bytecode buffer (v3..v10, incl. v7/t3) into the VM.
 * Returns main proto id (>= 0) on success, -1 on error (check luau_vm_error). */
int luau_vm_load(LuauVM *vm, const uint8_t *data, size_t len);

/* Execute a loaded proto with optional JSON arguments array.
 * Returns a heap-allocated JSON string describing execution result,
 * output lines, and recorded DOM/service ops. Caller frees with luau_vm_free_str. */
char *luau_vm_call(LuauVM *vm, int proto_id, const char *args_json);

/* Convenience: load and run main proto from raw bytecode bytes. */
char *luau_vm_string(LuauVM *vm, const uint8_t *data, size_t len);

/* Source-mode loader: scan and execute core Roblox API calls from plaintext Luau source.
 * Supports comments, game:GetService("..."), Instance.new("..."), property writes,
 * and basic return/print statements without requiring precompiled bytecode. */
char *luau_vm_eval_source(LuauVM *vm, const char *src, size_t len);

/* Drain accumulated DOM command JSON array and reset the buffer. */
char *luau_vm_drain_dom_ops(LuauVM *vm);

/* Structured runtime state accessors for Studio Explorer, Properties, Output, and Viewport. */
char *luau_vm_instances_json(const LuauVM *vm);
char *luau_vm_services_json(const LuauVM *vm);
char *luau_vm_output_json(const LuauVM *vm);

/* Return last error message (never NULL). */
const char *luau_vm_error(const LuauVM *vm);

/* Free a string returned by luau_vm_call / luau_vm_string / luau_vm_drain_dom_ops. */
void luau_vm_free_str(char *s);

/* Allocation helpers for WASM callers. */
void *luau_vm_alloc(size_t n);
void luau_vm_dealloc(void *ptr);

/* Version string. */
const char *luau_vm_version(void);

/* Count of DOM ops recorded so far (lifetime). */
uint32_t luau_vm_dom_op_count(const LuauVM *vm);

#ifdef __cplusplus
}
#endif

#endif /* HW_LUAU_VM_H */
