#ifndef HW_LUAU_LIFT_H
#define HW_LUAU_LIFT_H

#include "luau_bc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	LUAU_EXPR_NIL = 0,
	LUAU_EXPR_BOOL,
	LUAU_EXPR_NUM,
	LUAU_EXPR_INT,
	LUAU_EXPR_STR,
	LUAU_EXPR_VAR,
	LUAU_EXPR_UPVAL,
	LUAU_EXPR_GLOBAL,
	LUAU_EXPR_IMPORT,
	LUAU_EXPR_VARARG,
	LUAU_EXPR_TABLE,
	LUAU_EXPR_INDEX,
	LUAU_EXPR_FIELD,
	LUAU_EXPR_BINOP,
	LUAU_EXPR_UNOP,
	LUAU_EXPR_CONCAT,
	LUAU_EXPR_CALL,
	LUAU_EXPR_NAMECALL,
	LUAU_EXPR_CLOSURE,
	LUAU_EXPR_VEC,
	LUAU_EXPR_RAW
} LuauExprKind;

typedef struct LuauExpr LuauExpr;
typedef struct LuauStmt LuauStmt;
typedef struct LuauProtoLift LuauProtoLift;

typedef struct {
	LuauExpr *key; /* NULL for array element */
	LuauExpr *val;
} LuauTableEntry;

struct LuauExpr {
	LuauExprKind kind;
	union {
		int b;
		double num;
		int64_t iv;
		char *str; /* used by STR, VAR, UPVAL, GLOBAL, IMPORT, RAW */
		struct {
			LuauTableEntry *entries;
			size_t count;
		} table;
		struct {
			LuauExpr *obj;
			LuauExpr *key;
		} index;
		struct {
			LuauExpr *obj;
			char *field;
		} field;
		struct {
			const char *op;
			LuauExpr *lhs;
			LuauExpr *rhs;
		} binop;
		struct {
			const char *op;
			LuauExpr *arg;
		} unop;
		struct {
			LuauExpr **parts;
			size_t count;
		} concat;
		struct {
			LuauExpr *func;
			char *method; /* non-NULL for NAMECALL obj:method(...) */
			LuauExpr **args;
			size_t argc;
			int has_vararg;
		} call;
		struct {
			LuauProtoLift *proto;
			uint32_t proto_id;
			int is_dup;
		} closure;
		float vec[4];
	} u;
};

typedef enum {
	LUAU_STMT_BLOCK = 0,
	LUAU_STMT_LOCAL,
	LUAU_STMT_ASSIGN,
	LUAU_STMT_CALL,
	LUAU_STMT_RETURN,
	LUAU_STMT_IF,
	LUAU_STMT_WHILE,
	LUAU_STMT_REPEAT,
	LUAU_STMT_FOR_NUM,
	LUAU_STMT_FOR_GEN,
	LUAU_STMT_BREAK,
	LUAU_STMT_CONTINUE,
	LUAU_STMT_PARTIAL,
	LUAU_STMT_COMMENT
} LuauStmtKind;

typedef struct {
	LuauExpr *cond;
	LuauStmt **body;
	size_t count;
} LuauIfBranch;

struct LuauStmt {
	LuauStmtKind kind;
	uint32_t pc_start;
	uint32_t pc_end;
	char *note; /* optional trailing "-- LIFT PARTIAL: <reason>" */
	union {
		struct {
			LuauStmt **stmts;
			size_t count;
		} block;
		struct {
			LuauExpr **lhs;
			size_t lhs_count;
			LuauExpr **rhs;
			size_t rhs_count;
		} assign;
		struct {
			LuauExpr *expr;
		} call;
		struct {
			LuauExpr **vals;
			size_t count;
			int multi_ret;
		} ret;
		struct {
			LuauIfBranch *branches; /* [0] = if, [1..] = elseif */
			size_t branch_count;
			LuauStmt **else_body;
			size_t else_count;
		} if_stmt;
		struct {
			LuauExpr *cond;
			LuauStmt **body;
			size_t count;
		} loop;
		struct {
			char *var;
			LuauExpr *init;
			LuauExpr *limit;
			LuauExpr *step; /* may be NULL when step == 1 */
			LuauStmt **body;
			size_t count;
		} for_num;
		struct {
			char **vars;
			size_t var_count;
			LuauExpr *iter;
			LuauStmt **body;
			size_t count;
		} for_gen;
		struct {
			char *text;
		} msg;
	} u;
};

typedef struct {
	char reason[128];
	uint32_t count;
} LuauPartialReason;

struct LuauProtoLift {
	uint32_t proto_id;
	char *debugname;
	char **params;
	size_t param_count;
	int is_vararg;
	char **upval_names;
	size_t upval_count;
	LuauStmt **body;
	size_t body_count;
	size_t total_insns;
	size_t covered_insns;
	size_t partial_insns;
	size_t uncovered_insns;
};

typedef struct {
	uint8_t version;
	uint8_t types_version;
	uint8_t opcode_mode;
	uint32_t proto_count;
	uint32_t mainid;
	size_t bytes_consumed;
	size_t bytes_total;
	LuauProtoLift *main_proto;
	size_t total_insns;
	size_t covered_insns;
	size_t partial_insns;
	size_t uncovered_insns;
	LuauPartialReason *reasons;
	size_t reason_count;
	size_t reason_cap;
	int is_partial;
	char error[256];
} LuauLiftResult;

/* Lift a parsed LuauBytecode into an AST with coverage metrics.
 * Returns 0 on success, -1 on error (details in out->error). */
int luau_lift_bytecode(const LuauBytecode *bc, LuauLiftResult *out);

/* Free all memory owned by a LuauLiftResult. */
void luau_lift_free_result(LuauLiftResult *res);

/* Convenience helper for printers: format a Luau number literal. */
void luau_format_num(double v, char *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* HW_LUAU_LIFT_H */
