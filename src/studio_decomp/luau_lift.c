#include "luau_lift.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Opcode IDs matching LUAU_OPCODE_TABLE in luau_bc.c. */
enum {
	OP_NOP = 0,
	OP_BREAK = 1,
	OP_LOADNIL = 2,
	OP_LOADB = 3,
	OP_LOADN = 4,
	OP_LOADK = 5,
	OP_MOVE = 6,
	OP_GETGLOBAL = 7,
	OP_SETGLOBAL = 8,
	OP_GETUPVAL = 9,
	OP_SETUPVAL = 10,
	OP_CLOSEUPVALS = 11,
	OP_GETIMPORT = 12,
	OP_GETTABLE = 13,
	OP_SETTABLE = 14,
	OP_GETTABLEKS = 15,
	OP_SETTABLEKS = 16,
	OP_GETTABLEN = 17,
	OP_SETTABLEN = 18,
	OP_NEWCLOSURE = 19,
	OP_NAMECALL = 20,
	OP_CALL = 21,
	OP_RETURN = 22,
	OP_JUMP = 23,
	OP_JUMPBACK = 24,
	OP_JUMPIF = 25,
	OP_JUMPIFNOT = 26,
	OP_JUMPIFEQ = 27,
	OP_JUMPIFLE = 28,
	OP_JUMPIFLT = 29,
	OP_JUMPIFNOTEQ = 30,
	OP_JUMPIFNOTLE = 31,
	OP_JUMPIFNOTLT = 32,
	OP_ADD = 33,
	OP_SUB = 34,
	OP_MUL = 35,
	OP_DIV = 36,
	OP_MOD = 37,
	OP_POW = 38,
	OP_ADDK = 39,
	OP_SUBK = 40,
	OP_MULK = 41,
	OP_DIVK = 42,
	OP_MODK = 43,
	OP_POWK = 44,
	OP_AND = 45,
	OP_OR = 46,
	OP_ANDK = 47,
	OP_ORK = 48,
	OP_CONCAT = 49,
	OP_NOT = 50,
	OP_MINUS = 51,
	OP_LENGTH = 52,
	OP_NEWTABLE = 53,
	OP_DUPTABLE = 54,
	OP_SETLIST = 55,
	OP_FORNPREP = 56,
	OP_FORNLOOP = 57,
	OP_FORGLOOP = 58,
	OP_FORGPREP_INEXT = 59,
	OP_FASTCALL3 = 60,
	OP_FORGPREP_NEXT = 61,
	OP_NATIVECALL = 62,
	OP_GETVARARGS = 63,
	OP_DUPCLOSURE = 64,
	OP_PREPVARARGS = 65,
	OP_LOADKX = 66,
	OP_JUMPX = 67,
	OP_FASTCALL = 68,
	OP_COVERAGE = 69,
	OP_CAPTURE = 70,
	OP_SUBRK = 71,
	OP_DIVRK = 72,
	OP_FASTCALL1 = 73,
	OP_FASTCALL2 = 74,
	OP_FASTCALL2K = 75,
	OP_FORGPREP = 76,
	OP_JUMPXEQKNIL = 77,
	OP_JUMPXEQKB = 78,
	OP_JUMPXEQKN = 79,
	OP_JUMPXEQKS = 80,
	OP_IDIV = 81,
	OP_IDIVK = 82
};

static char *xstrdup(const char *s) {
	if (!s) s = "";
	size_t n = strlen(s);
	char *p = (char *)malloc(n + 1);
	if (!p) return NULL;
	memcpy(p, s, n + 1);
	return p;
}

void luau_format_num(double v, char *buf, size_t cap) {
	if (!buf || cap == 0) return;
	if (isnan(v)) {
		snprintf(buf, cap, "(0/0)");
	} else if (isinf(v)) {
		snprintf(buf, cap, "%s", v > 0 ? "math.huge" : "-math.huge");
	} else if (v == floor(v) && fabs(v) < 1e15) {
		snprintf(buf, cap, "%.0f", v == 0.0 ? 0.0 : v);
	} else {
		snprintf(buf, cap, "%.17g", v);
	}
}

static LuauExpr *expr_new(LuauExprKind kind) {
	LuauExpr *e = (LuauExpr *)calloc(1, sizeof(LuauExpr));
	if (e) e->kind = kind;
	return e;
}

static LuauStmt *stmt_new(LuauStmtKind kind, uint32_t pc_s, uint32_t pc_e) {
	LuauStmt *s = (LuauStmt *)calloc(1, sizeof(LuauStmt));
	if (s) {
		s->kind = kind;
		s->pc_start = pc_s;
		s->pc_end = pc_e;
	}
	return s;
}

static void proto_lift_free(LuauProtoLift *pl);

static void expr_free(LuauExpr *e) {
	if (!e) return;
	switch (e->kind) {
	case LUAU_EXPR_STR:
	case LUAU_EXPR_VAR:
	case LUAU_EXPR_UPVAL:
	case LUAU_EXPR_GLOBAL:
	case LUAU_EXPR_IMPORT:
	case LUAU_EXPR_RAW:
		free(e->u.str);
		break;
	case LUAU_EXPR_TABLE:
		for (size_t i = 0; i < e->u.table.count; i++) {
			expr_free(e->u.table.entries[i].key);
			expr_free(e->u.table.entries[i].val);
		}
		free(e->u.table.entries);
		break;
	case LUAU_EXPR_INDEX:
		expr_free(e->u.index.obj);
		expr_free(e->u.index.key);
		break;
	case LUAU_EXPR_FIELD:
		expr_free(e->u.field.obj);
		free(e->u.field.field);
		break;
	case LUAU_EXPR_BINOP:
		expr_free(e->u.binop.lhs);
		expr_free(e->u.binop.rhs);
		break;
	case LUAU_EXPR_UNOP:
		expr_free(e->u.unop.arg);
		break;
	case LUAU_EXPR_CONCAT:
		for (size_t i = 0; i < e->u.concat.count; i++) expr_free(e->u.concat.parts[i]);
		free(e->u.concat.parts);
		break;
	case LUAU_EXPR_CALL:
	case LUAU_EXPR_NAMECALL:
		expr_free(e->u.call.func);
		free(e->u.call.method);
		for (size_t i = 0; i < e->u.call.argc; i++) expr_free(e->u.call.args[i]);
		free(e->u.call.args);
		break;
	case LUAU_EXPR_CLOSURE:
		proto_lift_free(e->u.closure.proto);
		break;
	default:
		break;
	}
	free(e);
}

static void stmt_list_free(LuauStmt **list, size_t count);

static void stmt_free(LuauStmt *s) {
	if (!s) return;
	free(s->note);
	switch (s->kind) {
	case LUAU_STMT_BLOCK:
		stmt_list_free(s->u.block.stmts, s->u.block.count);
		break;
	case LUAU_STMT_LOCAL:
	case LUAU_STMT_ASSIGN:
		for (size_t i = 0; i < s->u.assign.lhs_count; i++) expr_free(s->u.assign.lhs[i]);
		free(s->u.assign.lhs);
		for (size_t i = 0; i < s->u.assign.rhs_count; i++) expr_free(s->u.assign.rhs[i]);
		free(s->u.assign.rhs);
		break;
	case LUAU_STMT_CALL:
		expr_free(s->u.call.expr);
		break;
	case LUAU_STMT_RETURN:
		for (size_t i = 0; i < s->u.ret.count; i++) expr_free(s->u.ret.vals[i]);
		free(s->u.ret.vals);
		break;
	case LUAU_STMT_IF:
		for (size_t i = 0; i < s->u.if_stmt.branch_count; i++) {
			expr_free(s->u.if_stmt.branches[i].cond);
			stmt_list_free(s->u.if_stmt.branches[i].body, s->u.if_stmt.branches[i].count);
		}
		free(s->u.if_stmt.branches);
		stmt_list_free(s->u.if_stmt.else_body, s->u.if_stmt.else_count);
		break;
	case LUAU_STMT_WHILE:
	case LUAU_STMT_REPEAT:
		expr_free(s->u.loop.cond);
		stmt_list_free(s->u.loop.body, s->u.loop.count);
		break;
	case LUAU_STMT_FOR_NUM:
		free(s->u.for_num.var);
		expr_free(s->u.for_num.init);
		expr_free(s->u.for_num.limit);
		expr_free(s->u.for_num.step);
		stmt_list_free(s->u.for_num.body, s->u.for_num.count);
		break;
	case LUAU_STMT_FOR_GEN:
		for (size_t i = 0; i < s->u.for_gen.var_count; i++) free(s->u.for_gen.vars[i]);
		free(s->u.for_gen.vars);
		expr_free(s->u.for_gen.iter);
		stmt_list_free(s->u.for_gen.body, s->u.for_gen.count);
		break;
	case LUAU_STMT_PARTIAL:
	case LUAU_STMT_COMMENT:
		free(s->u.msg.text);
		break;
	default:
		break;
	}
	free(s);
}

static void stmt_list_free(LuauStmt **list, size_t count) {
	if (!list) return;
	for (size_t i = 0; i < count; i++) stmt_free(list[i]);
	free(list);
}

static void proto_lift_free(LuauProtoLift *pl) {
	if (!pl) return;
	free(pl->debugname);
	for (size_t i = 0; i < pl->param_count; i++) free(pl->params[i]);
	free(pl->params);
	for (size_t i = 0; i < pl->upval_count; i++) free(pl->upval_names[i]);
	free(pl->upval_names);
	stmt_list_free(pl->body, pl->body_count);
	free(pl);
}

void luau_lift_free_result(LuauLiftResult *res) {
	if (!res) return;
	proto_lift_free(res->main_proto);
	free(res->reasons);
	memset(res, 0, sizeof(*res));
}

/* ---- Dynamic statement list helper ---- */
typedef struct {
	LuauStmt **items;
	size_t count;
	size_t cap;
} StmtVec;

static void sv_push(StmtVec *v, LuauStmt *s) {
	if (!s) return;
	if (v->count == v->cap) {
		size_t nc = v->cap ? v->cap * 2 : 16;
		LuauStmt **ni = (LuauStmt **)realloc(v->items, nc * sizeof(LuauStmt *));
		if (!ni) {
			stmt_free(s);
			return;
		}
		v->items = ni;
		v->cap = nc;
	}
	v->items[v->count++] = s;
}

typedef struct {
	int64_t start_pc;
	int64_t end_pc;
} LoopCtx;

typedef struct {
	int active;
	uint8_t obj_reg;
	char method[128];
} NamecallState;

typedef struct {
	const LuauBytecode *bc;
	const LuauProto *proto;
	LuauLiftResult *res;
	int depth;
	LuauInsn *insns;
	size_t insn_count;
	int32_t *pc_to_idx; /* size = proto->sizecode */
	uint8_t *cov;       /* 0 = uncovered, 1 = covered, 2 = partial */
	char reg_name[256][64];
	int reg_has_name[256];
	NamecallState nc[256];
	LoopCtx loops[32];
	int loop_depth;
	int open_top_valid;
	uint8_t open_top_reg;
	int open_top_is_vararg;
	char upval_fallback[256][64];
	size_t upval_fallback_count;
} LifterCtx;

static void record_reason(LuauLiftResult *res, const char *reason) {
	if (!res || !reason) return;
	res->is_partial = 1;
	char key[sizeof(res->reasons[0].reason)];
	snprintf(key, sizeof(key), "%s", reason);
	for (size_t i = 0; i < res->reason_count; i++) {
		if (strcmp(res->reasons[i].reason, key) == 0) {
			res->reasons[i].count++;
			return;
		}
	}
	if (res->reason_count == res->reason_cap) {
		size_t nc = res->reason_cap ? res->reason_cap * 2 : 16;
		LuauPartialReason *nr = (LuauPartialReason *)realloc(res->reasons, nc * sizeof(LuauPartialReason));
		if (!nr) return;
		res->reasons = nr;
		res->reason_cap = nc;
	}
	LuauPartialReason *r = &res->reasons[res->reason_count++];
	memcpy(r->reason, key, sizeof(r->reason));
	r->count = 1;
}

static inline uint32_t insn_u16_d(const LuauInsn *ins) {
	return (uint32_t)ins->d & 0xFFFFu;
}

static void mark_cov(LifterCtx *ctx, size_t idx, uint8_t state) {
	if (!ctx->cov || idx >= ctx->insn_count) return;
	if (state > ctx->cov[idx]) ctx->cov[idx] = state;
}

static const char *get_reg_name(const LifterCtx *ctx, uint8_t r, uint32_t pc, char *tmp, size_t cap) {
	/* Prefer live locvar matching half-open [start_pc, end_pc). */
	for (uint32_t i = 0; i < ctx->proto->nlocvars; i++) {
		const LuauLocVar *lv = &ctx->proto->locvars[i];
		if (lv->reg == r && pc >= lv->start_pc && (pc < lv->end_pc || (lv->start_pc == lv->end_pc && pc == lv->start_pc))) {
			const char *nm = luau_bc_string(ctx->bc, lv->name_idx);
			if (luau_is_valid_ident(nm)) return nm;
		}
	}
	if (ctx->reg_has_name[r]) return ctx->reg_name[r];
	snprintf(tmp, cap, "v%u", (unsigned)r);
	return tmp;
}

static int is_synthetic_name(const char *s) {
	if (!s || !s[0]) return 1;
	const char *p = NULL;
	if (s[0] == 'v')
		p = s + 1;
	else if (strncmp(s, "arg", 3) == 0)
		p = s + 3;
	else if (strncmp(s, "upval_", 6) == 0)
		p = s + 6;
	else
		return 0;
	if (!*p) return 0;
	while (*p) {
		if (*p < '0' || *p > '9') return 0;
		p++;
	}
	return 1;
}

static const char *get_upval_name(const LifterCtx *ctx, uint8_t u, char *tmp, size_t cap) {
	if (u < ctx->proto->nupvalnames) {
		const char *nm = luau_bc_string(ctx->bc, ctx->proto->upvalnames[u]);
		if (luau_is_valid_ident(nm)) return nm;
	}
	if ((size_t)u < ctx->upval_fallback_count && ctx->upval_fallback[u][0] != '\0') {
		return ctx->upval_fallback[u];
	}
	snprintf(tmp, cap, "upval_%u", (unsigned)u);
	return tmp;
}

static LuauExpr *make_var(const LifterCtx *ctx, uint8_t r, uint32_t pc) {
	char tmp[64];
	LuauExpr *e = expr_new(LUAU_EXPR_VAR);
	if (e) e->u.str = xstrdup(get_reg_name(ctx, r, pc, tmp, sizeof(tmp)));
	return e;
}

static LuauExpr *make_member(LuauExpr *obj, const char *key) {
	if (luau_is_valid_ident(key)) {
		LuauExpr *e = expr_new(LUAU_EXPR_FIELD);
		if (!e) {
			expr_free(obj);
			return NULL;
		}
		e->u.field.obj = obj;
		e->u.field.field = xstrdup(key);
		return e;
	}
	LuauExpr *k = expr_new(LUAU_EXPR_STR);
	if (!k) {
		expr_free(obj);
		return NULL;
	}
	k->u.str = xstrdup(key ? key : "");
	LuauExpr *e = expr_new(LUAU_EXPR_INDEX);
	if (!e) {
		expr_free(obj);
		expr_free(k);
		return NULL;
	}
	e->u.index.obj = obj;
	e->u.index.key = k;
	return e;
}

static char *resolve_import_str(const LifterCtx *ctx, uint32_t iid) {
	uint32_t cnt = (iid >> 30) & 3u;
	if (cnt == 0) return xstrdup("nil");
	uint32_t ids[3] = {(iid >> 20) & 0x3FFu, (iid >> 10) & 0x3FFu, iid & 0x3FFu};
	char buf[256];
	size_t pos = 0;
	buf[0] = '\0';
	for (uint32_t k = 0; k < cnt && k < 3; k++) {
		if (pos >= sizeof(buf) - 1) break;
		if (k > 0) buf[pos++] = '.';
		uint32_t idx = ids[k];
		int wrote;
		if (idx < ctx->proto->sizek && ctx->proto->consts && ctx->proto->consts[idx].tag == LUAU_CONST_STR) {
			const char *s = luau_bc_string(ctx->bc, ctx->proto->consts[idx].u.str_idx);
			wrote = snprintf(buf + pos, sizeof(buf) - pos, "%s", s);
		} else {
			wrote = snprintf(buf + pos, sizeof(buf) - pos, "k[%u]", idx);
		}
		if (wrote < 0) break;
		if ((size_t)wrote >= sizeof(buf) - pos) {
			pos = sizeof(buf) - 1;
			break;
		}
		pos += (size_t)wrote;
	}
	return xstrdup(buf);
}

static LuauExpr *const_to_expr(const LifterCtx *ctx, uint32_t kidx, int depth) {
	if (!ctx->proto->consts || kidx >= ctx->proto->sizek || depth > 4) {
		LuauExpr *e = expr_new(LUAU_EXPR_RAW);
		if (e) {
			char tmp[64];
			snprintf(tmp, sizeof(tmp), "nil --[[ bad k[%u] ]]", kidx);
			e->u.str = xstrdup(tmp);
		}
		return e;
	}
	const LuauConst *c = &ctx->proto->consts[kidx];
	switch (c->tag) {
	case LUAU_CONST_NIL:
		return expr_new(LUAU_EXPR_NIL);
	case LUAU_CONST_BOOL: {
		LuauExpr *e = expr_new(LUAU_EXPR_BOOL);
		if (e) e->u.b = c->u.b;
		return e;
	}
	case LUAU_CONST_NUM: {
		LuauExpr *e = expr_new(LUAU_EXPR_NUM);
		if (e) e->u.num = c->u.num;
		return e;
	}
	case LUAU_CONST_STR: {
		LuauExpr *e = expr_new(LUAU_EXPR_STR);
		if (e) e->u.str = xstrdup(luau_bc_string(ctx->bc, c->u.str_idx));
		return e;
	}
	case LUAU_CONST_IMPORT: {
		LuauExpr *e = expr_new(LUAU_EXPR_IMPORT);
		if (e) e->u.str = resolve_import_str(ctx, c->u.import_id);
		return e;
	}
	case LUAU_CONST_VEC: {
		LuauExpr *e = expr_new(LUAU_EXPR_VEC);
		if (e) memcpy(e->u.vec, c->u.vec, sizeof(e->u.vec));
		return e;
	}
	case LUAU_CONST_TABLE: {
		LuauExpr *e = expr_new(LUAU_EXPR_TABLE);
		if (!e) return NULL;
		if (c->u.tbl.len > 0 && c->u.tbl.keys) {
			e->u.table.entries = (LuauTableEntry *)calloc(c->u.tbl.len, sizeof(LuauTableEntry));
			if (e->u.table.entries) {
				e->u.table.count = c->u.tbl.len;
				for (uint32_t i = 0; i < c->u.tbl.len; i++) {
					e->u.table.entries[i].key = const_to_expr(ctx, c->u.tbl.keys[i], depth + 1);
					e->u.table.entries[i].val = expr_new(LUAU_EXPR_NIL);
				}
			}
		}
		return e;
	}
	case LUAU_CONST_TABLE_CONST: {
		LuauExpr *e = expr_new(LUAU_EXPR_TABLE);
		if (!e) return NULL;
		if (c->u.tbl_const.len > 0 && c->u.tbl_const.pairs) {
			e->u.table.entries = (LuauTableEntry *)calloc(c->u.tbl_const.len, sizeof(LuauTableEntry));
			if (e->u.table.entries) {
				e->u.table.count = c->u.tbl_const.len;
				for (uint32_t i = 0; i < c->u.tbl_const.len; i++) {
					uint32_t vidx = c->u.tbl_const.pairs[i].val_idx;
					e->u.table.entries[i].key = const_to_expr(ctx, c->u.tbl_const.pairs[i].key_idx, depth + 1);
					e->u.table.entries[i].val =
					    (vidx == UINT32_MAX) ? expr_new(LUAU_EXPR_NIL) : const_to_expr(ctx, vidx, depth + 1);
				}
			}
		}
		return e;
	}
	case LUAU_CONST_CLOSURE: {
		LuauExpr *e = expr_new(LUAU_EXPR_RAW);
		if (e) {
			char tmp[32];
			snprintf(tmp, sizeof(tmp), "proto_%u", c->u.closure_id);
			e->u.str = xstrdup(tmp);
		}
		return e;
	}
	default:
		return expr_new(LUAU_EXPR_NIL);
	}
}

static const char *const_str(const LifterCtx *ctx, uint32_t kidx) {
	if (ctx->proto->consts && kidx < ctx->proto->sizek && ctx->proto->consts[kidx].tag == LUAU_CONST_STR) {
		return luau_bc_string(ctx->bc, ctx->proto->consts[kidx].u.str_idx);
	}
	return NULL;
}

static LuauExpr *make_assign_stmt_local(LuauExpr *lhs, LuauExpr *rhs, uint32_t pc, uint32_t pc_end) {
	LuauStmt *s = stmt_new(LUAU_STMT_LOCAL, pc, pc_end);
	if (!s) {
		expr_free(lhs);
		expr_free(rhs);
		return NULL;
	}
	s->u.assign.lhs = (LuauExpr **)malloc(sizeof(LuauExpr *));
	s->u.assign.rhs = (LuauExpr **)malloc(sizeof(LuauExpr *));
	if (!s->u.assign.lhs || !s->u.assign.rhs) {
		free(s->u.assign.lhs);
		free(s->u.assign.rhs);
		free(s);
		expr_free(lhs);
		expr_free(rhs);
		return NULL;
	}
	s->u.assign.lhs[0] = lhs;
	s->u.assign.lhs_count = 1;
	s->u.assign.rhs[0] = rhs;
	s->u.assign.rhs_count = 1;
	return (LuauExpr *)s;
}

static void emit_local(StmtVec *out, LifterCtx *ctx, uint8_t reg, LuauExpr *rhs, uint32_t pc, uint32_t pc_end) {
	ctx->nc[reg].active = 0;
	if (ctx->open_top_valid && reg == ctx->open_top_reg) ctx->open_top_valid = 0;
	LuauExpr *lhs = make_var(ctx, reg, pc);
	LuauStmt *s = (LuauStmt *)make_assign_stmt_local(lhs, rhs, pc, pc_end);
	sv_push(out, s);
}

static void emit_assign(StmtVec *out, LuauExpr *lhs, LuauExpr *rhs, uint32_t pc, uint32_t pc_end) {
	LuauStmt *s = stmt_new(LUAU_STMT_ASSIGN, pc, pc_end);
	if (!s) {
		expr_free(lhs);
		expr_free(rhs);
		return;
	}
	s->u.assign.lhs = (LuauExpr **)malloc(sizeof(LuauExpr *));
	s->u.assign.rhs = (LuauExpr **)malloc(sizeof(LuauExpr *));
	if (!s->u.assign.lhs || !s->u.assign.rhs) {
		free(s->u.assign.lhs);
		free(s->u.assign.rhs);
		free(s);
		expr_free(lhs);
		expr_free(rhs);
		return;
	}
	s->u.assign.lhs[0] = lhs;
	s->u.assign.lhs_count = 1;
	s->u.assign.rhs[0] = rhs;
	s->u.assign.rhs_count = 1;
	sv_push(out, s);
}

static void emit_partial_msg(StmtVec *out, LifterCtx *ctx, size_t idx, const char *reason, const char *text) {
	const LuauInsn *ins = &ctx->insns[idx];
	mark_cov(ctx, idx, 2);
	record_reason(ctx->res, reason);
	LuauStmt *s = stmt_new(LUAU_STMT_PARTIAL, ins->pc, ins->pc + ins->size);
	if (s) s->u.msg.text = xstrdup(text);
	sv_push(out, s);
}

static int is_cond_jump(uint8_t op) {
	return (op >= OP_JUMPIF && op <= OP_JUMPIFNOTLT) || (op >= OP_JUMPXEQKNIL && op <= OP_JUMPXEQKS);
}

/* Build condition expression for a conditional jump instruction.
 * want_fallthrough == 0: condition under which the jump IS TAKEN.
 * want_fallthrough == 1: condition under which execution FALLS THROUGH (jump NOT taken). */
static LuauExpr *build_cond(const LifterCtx *ctx, const LuauInsn *ins, int want_fallthrough) {
	want_fallthrough = want_fallthrough ? 1 : 0;
	LuauExpr *a = make_var(ctx, ins->a, ins->pc);
	if (ins->op == OP_JUMPIF) {
		if (want_fallthrough) {
			LuauExpr *u = expr_new(LUAU_EXPR_UNOP);
			if (!u) {
				expr_free(a);
				return NULL;
			}
			u->u.unop.op = "not ";
			u->u.unop.arg = a;
			return u;
		}
		return a;
	}
	if (ins->op == OP_JUMPIFNOT) {
		if (!want_fallthrough) {
			LuauExpr *u = expr_new(LUAU_EXPR_UNOP);
			if (!u) {
				expr_free(a);
				return NULL;
			}
			u->u.unop.op = "not ";
			u->u.unop.arg = a;
			return u;
		}
		return a;
	}
	LuauExpr *rhs = NULL;
	const char *op = "==";
	int use_not = 0;
	switch (ins->op) {
	case OP_JUMPIFEQ:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = want_fallthrough ? "~=" : "==";
		break;
	case OP_JUMPIFNOTEQ:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = want_fallthrough ? "==" : "~=";
		break;
	case OP_JUMPIFLT:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = "<";
		use_not = want_fallthrough;
		break;
	case OP_JUMPIFLE:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = "<=";
		use_not = want_fallthrough;
		break;
	case OP_JUMPIFNOTLT:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = "<";
		use_not = !want_fallthrough;
		break;
	case OP_JUMPIFNOTLE:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = "<=";
		use_not = !want_fallthrough;
		break;
	case OP_JUMPXEQKNIL: {
		int is_not = (ins->aux & 0x80000000u) != 0;
		rhs = expr_new(LUAU_EXPR_NIL);
		op = (is_not ^ want_fallthrough) ? "~=" : "==";
		break;
	}
	case OP_JUMPXEQKB: {
		int is_not = (ins->aux & 0x80000000u) != 0;
		rhs = expr_new(LUAU_EXPR_BOOL);
		if (rhs) rhs->u.b = (ins->aux & 1u) != 0;
		op = (is_not ^ want_fallthrough) ? "~=" : "==";
		break;
	}
	case OP_JUMPXEQKN:
	case OP_JUMPXEQKS: {
		int is_not = (ins->aux & 0x80000000u) != 0;
		rhs = const_to_expr(ctx, ins->aux & 0xFFFFFFu, 0);
		op = (is_not ^ want_fallthrough) ? "~=" : "==";
		break;
	}
	default:
		expr_free(a);
		return expr_new(LUAU_EXPR_BOOL);
	}
	if (use_not) {
		/* Emit parenthesized `not (lhs op rhs)` because Luau `not` binds tighter than `<` and `<=`. */
		char tmp_l[64], tmp_r[64], buf[160];
		const char *lname = get_reg_name(ctx, ins->a, ins->pc, tmp_l, sizeof(tmp_l));
		const char *rname = get_reg_name(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc, tmp_r, sizeof(tmp_r));
		expr_free(a);
		expr_free(rhs);
		LuauExpr *raw = expr_new(LUAU_EXPR_RAW);
		if (raw) {
			snprintf(buf, sizeof(buf), "not (%s %s %s)", lname, op, rname);
			raw->u.str = xstrdup(buf);
		}
		return raw;
	}
	LuauExpr *b = expr_new(LUAU_EXPR_BINOP);
	if (!b) {
		expr_free(a);
		expr_free(rhs);
		return NULL;
	}
	b->u.binop.op = op;
	b->u.binop.lhs = a;
	b->u.binop.rhs = rhs;
	return b;
}

static LuauProtoLift *lift_proto(const LuauBytecode *bc, uint32_t pid, LuauLiftResult *res, int depth,
                                 const char (*upval_fb)[64], size_t upval_fb_count);

static size_t lift_range(LifterCtx *ctx, size_t start, size_t end, StmtVec *out);

typedef enum {
	EDGE_FALLTHROUGH = 0,
	EDGE_LOOP_BREAK,
	EDGE_LOOP_CONTINUE,
	EDGE_FORWARD_RETURN,
	EDGE_WHILE_LOOP,
	EDGE_COND_IF_ELSE,
	EDGE_COND_CROSS_BLOCK,
	EDGE_UNSTRUCTURED
} JumpEdgeKind;

static JumpEdgeKind classify_jump_edge(const LifterCtx *ctx, size_t idx, size_t end, int64_t target_pc, int is_cond,
                                       int32_t *out_tidx) {
	const LuauInsn *ins = &ctx->insns[idx];
	uint32_t pc = ins->pc;
	uint32_t pc_end = pc + ins->size;
	*out_tidx = -1;

	if (target_pc == (int64_t)pc_end) return EDGE_FALLTHROUGH;
	if (!is_cond && idx + 1 == end && end < ctx->insn_count && target_pc == (int64_t)ctx->insns[end].pc) {
		return EDGE_FALLTHROUGH;
	}

	/* Check innermost and all enclosing loops for break / continue edges. */
	for (int d = ctx->loop_depth - 1; d >= 0; d--) {
		if (target_pc == ctx->loops[d].end_pc) return EDGE_LOOP_BREAK;
		if (target_pc == ctx->loops[d].start_pc) return EDGE_LOOP_CONTINUE;
	}

	if (ctx->pc_to_idx && target_pc >= 0 && (uint32_t)target_pc < ctx->proto->sizecode) {
		int32_t t_idx = ctx->pc_to_idx[target_pc];
		*out_tidx = t_idx;
		if (t_idx >= 0 && (size_t)t_idx < ctx->insn_count) {
			if (!is_cond && t_idx > (int32_t)idx && ctx->insns[t_idx].op == OP_RETURN) {
				return EDGE_FORWARD_RETURN;
			}
			if (is_cond && t_idx > (int32_t)idx + 1 && (size_t)t_idx <= end) {
				const LuauInsn *last = &ctx->insns[t_idx - 1];
				if ((last->op == OP_JUMPBACK || last->op == OP_JUMPX) && luau_insn_target_pc(last) == (int64_t)pc) {
					return EDGE_WHILE_LOOP;
				}
				return EDGE_COND_IF_ELSE;
			}
			if (is_cond && t_idx > (int32_t)idx) {
				return EDGE_COND_CROSS_BLOCK;
			}
		}
	}

	/* Backward jump inside an active loop acts as continue/back-edge. */
	if (ins->op == OP_JUMPBACK && ctx->loop_depth > 0) return EDGE_LOOP_CONTINUE;

	return EDGE_UNSTRUCTURED;
}

static LuauStmt *make_if_stmt_1(LuauExpr *cond, LuauStmt *single_body, uint32_t pc, uint32_t pc_end) {
	LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, pc_end);
	if (!s) {
		expr_free(cond);
		stmt_free(single_body);
		return NULL;
	}
	s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
	if (!s->u.if_stmt.branches) {
		free(s);
		expr_free(cond);
		stmt_free(single_body);
		return NULL;
	}
	s->u.if_stmt.branch_count = 1;
	s->u.if_stmt.branches[0].cond = cond;
	if (single_body) {
		s->u.if_stmt.branches[0].body = (LuauStmt **)malloc(sizeof(LuauStmt *));
		if (s->u.if_stmt.branches[0].body) {
			s->u.if_stmt.branches[0].body[0] = single_body;
			s->u.if_stmt.branches[0].count = 1;
		} else {
			stmt_free(single_body);
		}
	}
	return s;
}

static size_t resolve_jump_stmt(LifterCtx *ctx, size_t idx, size_t end, StmtVec *out) {
	const LuauInsn *ins = &ctx->insns[idx];
	uint32_t pc = ins->pc;
	uint32_t pc_end = pc + ins->size;
	int64_t target_pc = luau_insn_target_pc(ins);
	int is_cond = is_cond_jump(ins->op);
	int32_t t_idx = -1;
	JumpEdgeKind edge = classify_jump_edge(ctx, idx, end, target_pc, is_cond, &t_idx);

	switch (edge) {
	case EDGE_FALLTHROUGH:
		mark_cov(ctx, idx, 1);
		return idx + 1;

	case EDGE_LOOP_BREAK:
		mark_cov(ctx, idx, 1);
		if (!is_cond) {
			sv_push(out, stmt_new(LUAU_STMT_BREAK, pc, pc_end));
		} else {
			sv_push(out, make_if_stmt_1(build_cond(ctx, ins, 0), stmt_new(LUAU_STMT_BREAK, pc, pc_end), pc, pc_end));
		}
		return idx + 1;

	case EDGE_LOOP_CONTINUE:
		mark_cov(ctx, idx, 1);
		if (!is_cond) {
			sv_push(out, stmt_new(LUAU_STMT_CONTINUE, pc, pc_end));
		} else {
			sv_push(out, make_if_stmt_1(build_cond(ctx, ins, 0), stmt_new(LUAU_STMT_CONTINUE, pc, pc_end), pc, pc_end));
		}
		return idx + 1;

	case EDGE_FORWARD_RETURN: {
		/* Forward unconditional jump landing directly on a RETURN: emit that return cleanly. */
		mark_cov(ctx, idx, 1);
		const LuauInsn *ret = &ctx->insns[t_idx];
		LuauStmt *s = stmt_new(LUAU_STMT_RETURN, pc, ret->pc + ret->size);
		if (s && ret->b == 0) {
			if (ctx->open_top_valid && ctx->open_top_reg >= ret->a) {
				size_t nfixed = (size_t)(ctx->open_top_reg - ret->a);
				size_t nvals = nfixed + 1;
				s->u.ret.vals = (LuauExpr **)malloc(nvals * sizeof(LuauExpr *));
				if (s->u.ret.vals) {
					s->u.ret.count = nvals;
					for (size_t i = 0; i < nfixed; i++) {
						s->u.ret.vals[i] = make_var(ctx, (uint8_t)(ret->a + i), ret->pc);
					}
					s->u.ret.vals[nfixed] =
					    ctx->open_top_is_vararg ? expr_new(LUAU_EXPR_VARARG) : make_var(ctx, ctx->open_top_reg, ret->pc);
				}
				ctx->open_top_valid = 0;
			} else {
				s->u.ret.vals = (LuauExpr **)malloc(sizeof(LuauExpr *));
				if (s->u.ret.vals) {
					s->u.ret.vals[0] = make_var(ctx, ret->a, ret->pc);
					s->u.ret.count = 1;
				}
			}
			s->u.ret.multi_ret = 1;
		} else if (s && ret->b > 1) {
			size_t n = (size_t)(ret->b - 1);
			size_t max_n = (size_t)(256u - (uint32_t)ret->a);
			if (n > max_n) n = max_n;
			s->u.ret.vals = (LuauExpr **)malloc(n * sizeof(LuauExpr *));
			if (s->u.ret.vals) {
				s->u.ret.count = n;
				for (size_t i = 0; i < n; i++) s->u.ret.vals[i] = make_var(ctx, (uint8_t)(ret->a + i), ret->pc);
			}
		}
		sv_push(out, s);
		return idx + 1;
	}

	case EDGE_WHILE_LOOP: {
		mark_cov(ctx, idx, 1);
		mark_cov(ctx, (size_t)t_idx - 1, 1);
		LuauStmt *s = stmt_new(LUAU_STMT_WHILE, pc, (uint32_t)target_pc);
		if (s) s->u.loop.cond = build_cond(ctx, ins, 1);
		if (ctx->loop_depth < 32) {
			ctx->loops[ctx->loop_depth].start_pc = (int64_t)pc;
			ctx->loops[ctx->loop_depth].end_pc = target_pc;
			ctx->loop_depth++;
		}
		StmtVec body = {0};
		lift_range(ctx, idx + 1, (size_t)t_idx - 1, &body);
		if (ctx->loop_depth > 0) ctx->loop_depth--;
		if (s) {
			s->u.loop.body = body.items;
			s->u.loop.count = body.count;
			sv_push(out, s);
		} else {
			stmt_list_free(body.items, body.count);
		}
		return (size_t)t_idx;
	}

	case EDGE_COND_IF_ELSE: {
		mark_cov(ctx, idx, 1);
		LuauStmt *s = make_if_stmt_1(build_cond(ctx, ins, 1), NULL, pc, (uint32_t)target_pc);
		size_t then_end = (size_t)t_idx;
		size_t else_end = 0;
		const LuauInsn *tj = &ctx->insns[t_idx - 1];
		if (tj->op == OP_JUMP || tj->op == OP_JUMPX) {
			int64_t jt = luau_insn_target_pc(tj);
			if (ctx->pc_to_idx && jt >= 0 && (uint32_t)jt < ctx->proto->sizecode) {
				int32_t eidx = ctx->pc_to_idx[jt];
				if (eidx > t_idx && (size_t)eidx <= end) {
					mark_cov(ctx, (size_t)t_idx - 1, 1);
					then_end = (size_t)t_idx - 1;
					else_end = (size_t)eidx;
				}
			}
		} else if (tj->op == OP_LOADB && tj->c > 0) {
			/* Boolean materialization tail: LOADB A, b, +c executes in then-body and skips else-body. */
			int64_t jt = (int64_t)tj->pc + (int64_t)tj->size + (int64_t)tj->c;
			if (ctx->pc_to_idx && jt >= 0 && (uint32_t)jt < ctx->proto->sizecode) {
				int32_t eidx = ctx->pc_to_idx[jt];
				if (eidx > t_idx && (size_t)eidx <= end) {
					else_end = (size_t)eidx;
				}
			}
		}
		StmtVec then_body = {0};
		lift_range(ctx, idx + 1, then_end, &then_body);
		if (s) {
			s->u.if_stmt.branches[0].body = then_body.items;
			s->u.if_stmt.branches[0].count = then_body.count;
		} else {
			stmt_list_free(then_body.items, then_body.count);
		}
		if (else_end > (size_t)t_idx) {
			StmtVec else_body = {0};
			lift_range(ctx, (size_t)t_idx, else_end, &else_body);
			if (s && else_body.count == 1 && else_body.items[0]->kind == LUAU_STMT_IF && !else_body.items[0]->note) {
				LuauStmt *inner = else_body.items[0];
				size_t nb = 1 + inner->u.if_stmt.branch_count;
				LuauIfBranch *merged = (LuauIfBranch *)realloc(s->u.if_stmt.branches, nb * sizeof(LuauIfBranch));
				if (merged) {
					s->u.if_stmt.branches = merged;
					for (size_t k = 0; k < inner->u.if_stmt.branch_count; k++) {
						s->u.if_stmt.branches[1 + k] = inner->u.if_stmt.branches[k];
					}
					s->u.if_stmt.branch_count = nb;
					s->u.if_stmt.else_body = inner->u.if_stmt.else_body;
					s->u.if_stmt.else_count = inner->u.if_stmt.else_count;
					free(inner->u.if_stmt.branches);
					free(inner->note);
					free(inner);
					free(else_body.items);
				} else {
					s->u.if_stmt.else_body = else_body.items;
					s->u.if_stmt.else_count = else_body.count;
				}
			} else if (s) {
				s->u.if_stmt.else_body = else_body.items;
				s->u.if_stmt.else_count = else_body.count;
			} else {
				stmt_list_free(else_body.items, else_body.count);
			}
			sv_push(out, s);
			return else_end;
		}
		sv_push(out, s);
		return (size_t)t_idx;
	}

	case EDGE_COND_CROSS_BLOCK: {
		/* Short-circuit / guard branch whose target lies past current block end:
		 * execute the guarded tail inside if <cond> then ... end. */
		mark_cov(ctx, idx, 1);
		if (idx + 1 >= end) {
			return idx + 1;
		}
		LuauStmt *s = make_if_stmt_1(build_cond(ctx, ins, 1), NULL, pc, (uint32_t)target_pc);
		StmtVec body = {0};
		lift_range(ctx, idx + 1, end, &body);
		if (s) {
			s->u.if_stmt.branches[0].body = body.items;
			s->u.if_stmt.branches[0].count = body.count;
			sv_push(out, s);
		} else {
			stmt_list_free(body.items, body.count);
		}
		return end;
	}

	case EDGE_UNSTRUCTURED:
	default: {
		const char *opn = ins->op < LUAU_OPCODE_COUNT ? LUAU_OPCODE_TABLE[ins->op].name : "JUMP";
		if (!is_cond) {
			char msg[96];
			snprintf(msg, sizeof(msg), "unstructured %s to pc=%lld", opn, (long long)target_pc);
			emit_partial_msg(out, ctx, idx, ins->op == OP_JUMPBACK ? "unstructured JUMPBACK" : "unstructured JUMP",
			                 msg);
			return idx + 1;
		}
		LuauStmt *s = make_if_stmt_1(build_cond(ctx, ins, 0), NULL, pc, pc_end);
		char note[96], reason[64];
		snprintf(note, sizeof(note), "unstructured jump to pc=%lld", (long long)target_pc);
		snprintf(reason, sizeof(reason), "unstructured %s", opn);
		if (s) s->note = xstrdup(note);
		mark_cov(ctx, idx, 2);
		record_reason(ctx->res, reason);
		sv_push(out, s);
		return idx + 1;
	}
	}
}

static int is_active_loop_head(const LifterCtx *ctx, int64_t pc) {
	for (int d = ctx->loop_depth - 1; d >= 0; d--) {
		if (ctx->loops[d].start_pc == pc) return 1;
	}
	return 0;
}

static size_t lift_stmt_at(LifterCtx *ctx, size_t idx, size_t end, StmtVec *out) {
	const LuauInsn *ins = &ctx->insns[idx];
	uint32_t pc = ins->pc;
	uint32_t pc_end = pc + ins->size;
	int64_t target_pc = luau_insn_target_pc(ins);

	/* Detect structured repeat ... until <cond> or while true / multi-insn-cond while loop:
	 * a backward jump inside (idx, end) targeting this instruction's PC. */
	if (!is_active_loop_head(ctx, (int64_t)pc) && ins->op != OP_FORNPREP && ins->op != OP_FORGPREP &&
	    ins->op != OP_FORGPREP_INEXT && ins->op != OP_FORGPREP_NEXT) {
		size_t back_idx = 0;
		int back_is_jumpback = 0;
		for (size_t j = end; j > idx + 1; j--) {
			const LuauInsn *cand = &ctx->insns[j - 1];
			if ((is_cond_jump(cand->op) || cand->op == OP_JUMPBACK || cand->op == OP_JUMPX) &&
			    luau_insn_target_pc(cand) == (int64_t)pc) {
				back_idx = j - 1;
				back_is_jumpback = (cand->op == OP_JUMPBACK || cand->op == OP_JUMPX);
				break;
			}
		}
		if (back_idx > idx) {
			const LuauInsn *tail_ins = &ctx->insns[back_idx];
			int64_t exit_pc = (int64_t)tail_ins->pc + (int64_t)tail_ins->size;
			if (back_is_jumpback) {
				/* If idx itself is a cond jump directly exiting to exit_pc, let EDGE_WHILE_LOOP handle it. */
				if (!(is_cond_jump(ins->op) && target_pc == exit_pc)) {
					mark_cov(ctx, back_idx, 1);
					LuauStmt *s = stmt_new(LUAU_STMT_WHILE, pc, (uint32_t)exit_pc);
					if (s) {
						LuauExpr *cond_true = expr_new(LUAU_EXPR_BOOL);
						if (cond_true) cond_true->u.b = 1;
						s->u.loop.cond = cond_true;
						if (ctx->loop_depth < 32) {
							ctx->loops[ctx->loop_depth].start_pc = (int64_t)pc;
							ctx->loops[ctx->loop_depth].end_pc = exit_pc;
							ctx->loop_depth++;
						}
						StmtVec body = {0};
						lift_range(ctx, idx, back_idx, &body);
						if (ctx->loop_depth > 0) ctx->loop_depth--;
						s->u.loop.body = body.items;
						s->u.loop.count = body.count;
						sv_push(out, s);
					}
					return back_idx + 1;
				}
			} else {
				mark_cov(ctx, back_idx, 1);
				LuauStmt *s = stmt_new(LUAU_STMT_REPEAT, pc, (uint32_t)exit_pc);
				if (s) {
					s->u.loop.cond = build_cond(ctx, tail_ins, 1);
					if (ctx->loop_depth < 32) {
						ctx->loops[ctx->loop_depth].start_pc = (int64_t)pc;
						ctx->loops[ctx->loop_depth].end_pc = exit_pc;
						ctx->loop_depth++;
					}
					StmtVec body = {0};
					lift_range(ctx, idx, back_idx, &body);
					if (ctx->loop_depth > 0) ctx->loop_depth--;
					s->u.loop.body = body.items;
					s->u.loop.count = body.count;
					sv_push(out, s);
				}
				return back_idx + 1;
			}
		}
	}

	if (ins->op == OP_JUMP || ins->op == OP_JUMPBACK || ins->op == OP_JUMPX || is_cond_jump(ins->op)) {
		return resolve_jump_stmt(ctx, idx, end, out);
	}

	switch (ins->op) {
	case OP_NOP:
	case OP_BREAK:
	case OP_PREPVARARGS:
	case OP_NATIVECALL:
	case OP_COVERAGE:
	case OP_CAPTURE:
	case OP_CLOSEUPVALS:
	case OP_FORNLOOP:
	case OP_FORGLOOP:
		mark_cov(ctx, idx, 1);
		return idx + 1;

	case OP_FASTCALL:
	case OP_FASTCALL1:
	case OP_FASTCALL2:
	case OP_FASTCALL2K:
	case OP_FASTCALL3: {
		/* Standard Studio 0.751 bytecode pairs FASTCALL* (c > 0) with a fallback CALL.
		 * Only emit a direct builtin call when c == 0 (no fallback CALL) and builtin id is valid. */
		mark_cov(ctx, idx, 1);
		if (ins->c == 0) {
			const char *bn = luau_builtin_name(ins->a);
			if (bn && strcmp(bn, "NONE") != 0) {
				LuauExpr *ce = expr_new(LUAU_EXPR_CALL);
				if (ce) {
					LuauExpr *fn = expr_new(LUAU_EXPR_IMPORT);
					if (fn) fn->u.str = xstrdup(bn);
					ce->u.call.func = fn;
					size_t argc = 0;
					if (ins->op == OP_FASTCALL1)
						argc = 1;
					else if (ins->op == OP_FASTCALL2 || ins->op == OP_FASTCALL2K)
						argc = 2;
					else if (ins->op == OP_FASTCALL3)
						argc = 3;
					if (argc > 0) {
						ce->u.call.args = (LuauExpr **)calloc(argc, sizeof(LuauExpr *));
						if (ce->u.call.args) {
							ce->u.call.argc = argc;
							ce->u.call.args[0] = make_var(ctx, ins->b, pc);
							if (ins->op == OP_FASTCALL2) {
								ce->u.call.args[1] = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), pc);
							} else if (ins->op == OP_FASTCALL2K) {
								ce->u.call.args[1] = const_to_expr(ctx, ins->aux, 0);
							} else if (ins->op == OP_FASTCALL3) {
								ce->u.call.args[1] = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), pc);
								ce->u.call.args[2] = make_var(ctx, (uint8_t)((ins->aux >> 8) & 0xFFu), pc);
							}
						}
					}
					LuauStmt *s = stmt_new(LUAU_STMT_CALL, pc, pc_end);
					if (s) {
						s->u.call.expr = ce;
						sv_push(out, s);
					} else {
						expr_free(ce);
					}
				}
			}
		}
		return idx + 1;
	}

	case OP_LOADNIL:
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, expr_new(LUAU_EXPR_NIL), pc, pc_end);
		return idx + 1;

	case OP_LOADB: {
		/* Recognize Luau boolean materialization: LOADB A, 0, +1; LOADB A, 1, 0
		 * (including when LOADB A, b, +c sits at the end of a structured then-block). */
		LuauExpr *b = expr_new(LUAU_EXPR_BOOL);
		if (b) b->u.b = ins->b != 0;
		if (ins->c == 1 && idx + 1 < end && ctx->insns[idx + 1].op == OP_LOADB && ctx->insns[idx + 1].a == ins->a &&
		    ctx->insns[idx + 1].c == 0) {
			mark_cov(ctx, idx, 1);
			mark_cov(ctx, idx + 1, 1);
			emit_local(out, ctx, ins->a, b, pc, pc_end);
			return idx + 2;
		}
		if (ins->c > 0 && idx + 1 == end && idx + 1 < ctx->insn_count) {
			mark_cov(ctx, idx, 1);
			emit_local(out, ctx, ins->a, b, pc, pc_end);
			return idx + 1;
		}
		if (ins->c == 1 && idx + 1 < ctx->insn_count) {
			mark_cov(ctx, idx, 1);
			emit_local(out, ctx, ins->a, b, pc, pc_end);
			return idx + 1;
		}
		emit_local(out, ctx, ins->a, b, pc, pc_end);
		if (ins->c) {
			mark_cov(ctx, idx, 2);
			record_reason(ctx->res, "LOADB conditional skip");
			char note[64];
			snprintf(note, sizeof(note), "LOADB skip +%u", ins->c);
			if (out->count > 0) out->items[out->count - 1]->note = xstrdup(note);
		} else {
			mark_cov(ctx, idx, 1);
		}
		return idx + 1;
	}

	case OP_LOADN: {
		LuauExpr *n = expr_new(LUAU_EXPR_INT);
		if (n) n->u.iv = ins->d;
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, n, pc, pc_end);
		return idx + 1;
	}

	case OP_LOADK:
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, const_to_expr(ctx, insn_u16_d(ins), 0), pc, pc_end);
		return idx + 1;

	case OP_LOADKX:
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, const_to_expr(ctx, ins->aux, 0), pc, pc_end);
		return idx + 1;

	case OP_MOVE:
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, make_var(ctx, ins->b, pc), pc, pc_end);
		return idx + 1;

	case OP_GETGLOBAL: {
		const char *g = const_str(ctx, ins->aux);
		mark_cov(ctx, idx, 1);
		if (g) {
			LuauExpr *e = expr_new(LUAU_EXPR_GLOBAL);
			if (e) e->u.str = xstrdup(g);
			emit_local(out, ctx, ins->a, e, pc, pc_end);
		} else {
			LuauExpr *gvar = expr_new(LUAU_EXPR_GLOBAL);
			if (gvar) gvar->u.str = xstrdup("_G");
			LuauExpr *idx_e = expr_new(LUAU_EXPR_INDEX);
			if (idx_e) {
				idx_e->u.index.obj = gvar;
				idx_e->u.index.key = const_to_expr(ctx, ins->aux, 0);
			} else {
				expr_free(gvar);
			}
			emit_local(out, ctx, ins->a, idx_e, pc, pc_end);
		}
		return idx + 1;
	}

	case OP_SETGLOBAL: {
		const char *g = const_str(ctx, ins->aux);
		mark_cov(ctx, idx, 1);
		LuauExpr *lhs = NULL;
		if (g) {
			lhs = expr_new(LUAU_EXPR_GLOBAL);
			if (lhs) lhs->u.str = xstrdup(g);
		} else {
			LuauExpr *gvar = expr_new(LUAU_EXPR_GLOBAL);
			if (gvar) gvar->u.str = xstrdup("_G");
			lhs = expr_new(LUAU_EXPR_INDEX);
			if (lhs) {
				lhs->u.index.obj = gvar;
				lhs->u.index.key = const_to_expr(ctx, ins->aux, 0);
			} else {
				expr_free(gvar);
			}
		}
		emit_assign(out, lhs, make_var(ctx, ins->a, pc), pc, pc_end);
		return idx + 1;
	}

	case OP_GETUPVAL: {
		char tmp[64];
		LuauExpr *u = expr_new(LUAU_EXPR_UPVAL);
		if (u) u->u.str = xstrdup(get_upval_name(ctx, ins->b, tmp, sizeof(tmp)));
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, u, pc, pc_end);
		return idx + 1;
	}

	case OP_SETUPVAL: {
		char tmp[64];
		LuauExpr *u = expr_new(LUAU_EXPR_UPVAL);
		if (u) u->u.str = xstrdup(get_upval_name(ctx, ins->b, tmp, sizeof(tmp)));
		mark_cov(ctx, idx, 1);
		emit_assign(out, u, make_var(ctx, ins->a, pc), pc, pc_end);
		return idx + 1;
	}

	case OP_GETIMPORT: {
		mark_cov(ctx, idx, 1);
		if (ins->aux == 0) {
			emit_local(out, ctx, ins->a, const_to_expr(ctx, insn_u16_d(ins), 0), pc, pc_end);
			return idx + 1;
		}
		char *imp = resolve_import_str(ctx, ins->aux);
		LuauExpr *e = expr_new(LUAU_EXPR_IMPORT);
		if (e)
			e->u.str = imp;
		else
			free(imp);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_GETTABLE: {
		LuauExpr *e = expr_new(LUAU_EXPR_INDEX);
		if (e) {
			e->u.index.obj = make_var(ctx, ins->b, pc);
			e->u.index.key = make_var(ctx, ins->c, pc);
		}
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_SETTABLE: {
		LuauExpr *lhs = expr_new(LUAU_EXPR_INDEX);
		if (lhs) {
			lhs->u.index.obj = make_var(ctx, ins->b, pc);
			lhs->u.index.key = make_var(ctx, ins->c, pc);
		}
		mark_cov(ctx, idx, 1);
		emit_assign(out, lhs, make_var(ctx, ins->a, pc), pc, pc_end);
		return idx + 1;
	}

	case OP_GETTABLEKS: {
		const char *key = const_str(ctx, ins->aux);
		LuauExpr *e = make_member(make_var(ctx, ins->b, pc), key ? key : "");
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_SETTABLEKS: {
		const char *key = const_str(ctx, ins->aux);
		LuauExpr *lhs = make_member(make_var(ctx, ins->b, pc), key ? key : "");
		mark_cov(ctx, idx, 1);
		emit_assign(out, lhs, make_var(ctx, ins->a, pc), pc, pc_end);
		return idx + 1;
	}

	case OP_GETTABLEN: {
		LuauExpr *e = expr_new(LUAU_EXPR_INDEX);
		if (e) {
			e->u.index.obj = make_var(ctx, ins->b, pc);
			LuauExpr *k = expr_new(LUAU_EXPR_INT);
			if (k) k->u.iv = (int64_t)ins->c + 1;
			e->u.index.key = k;
		}
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_SETTABLEN: {
		LuauExpr *lhs = expr_new(LUAU_EXPR_INDEX);
		if (lhs) {
			lhs->u.index.obj = make_var(ctx, ins->b, pc);
			LuauExpr *k = expr_new(LUAU_EXPR_INT);
			if (k) k->u.iv = (int64_t)ins->c + 1;
			lhs->u.index.key = k;
		}
		mark_cov(ctx, idx, 1);
		emit_assign(out, lhs, make_var(ctx, ins->a, pc), pc, pc_end);
		return idx + 1;
	}

	case OP_NEWTABLE:
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, expr_new(LUAU_EXPR_TABLE), pc, pc_end);
		return idx + 1;

	case OP_DUPTABLE:
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, const_to_expr(ctx, insn_u16_d(ins), 0), pc, pc_end);
		return idx + 1;

	case OP_SETLIST: {
		int cnt = ins->c > 0 ? (int)ins->c - 1 : 0;
		if (cnt > 0) {
			mark_cov(ctx, idx, 1);
			for (int k = 0; k < cnt && (uint32_t)ins->b + (uint32_t)k < 256u; k++) {
				LuauExpr *lhs = expr_new(LUAU_EXPR_INDEX);
				lhs->u.index.obj = make_var(ctx, ins->a, pc);
				LuauExpr *idx_e = expr_new(LUAU_EXPR_INT);
				idx_e->u.iv = (int64_t)ins->aux + k;
				lhs->u.index.key = idx_e;
				emit_assign(out, lhs, make_var(ctx, (uint8_t)(ins->b + k), pc), pc, pc_end);
			}
		} else {
			/* Variable-count SETLIST (c == 0): copy R(B)..R(open_top) into R(A)[aux..]. */
			mark_cov(ctx, idx, 1);
			uint32_t base_idx = ins->aux;
			uint8_t tail_reg = ins->b;
			if (ctx->open_top_valid && ctx->open_top_reg > ins->b) {
				for (uint32_t r = ins->b; r < ctx->open_top_reg; r++) {
					LuauExpr *lhs = expr_new(LUAU_EXPR_INDEX);
					if (lhs) {
						lhs->u.index.obj = make_var(ctx, ins->a, pc);
						LuauExpr *idx_e = expr_new(LUAU_EXPR_INT);
						if (idx_e) idx_e->u.iv = (int64_t)base_idx;
						lhs->u.index.key = idx_e;
					}
					emit_assign(out, lhs, make_var(ctx, (uint8_t)r, pc), pc, pc_end);
					base_idx++;
				}
				tail_reg = ctx->open_top_reg;
			}
			char tmp_a[64], tmp_b[64], buf[256];
			const char *na = get_reg_name(ctx, ins->a, pc, tmp_a, sizeof(tmp_a));
			const char *nb = (ctx->open_top_valid && ctx->open_top_is_vararg && ctx->open_top_reg == tail_reg)
			                     ? "..."
			                     : get_reg_name(ctx, tail_reg, pc, tmp_b, sizeof(tmp_b));
			ctx->open_top_valid = 0;
			snprintf(buf, sizeof(buf), "for __i = 1, select(\"#\", %s) do %s[%u + __i - 1] = select(__i, %s) end", nb,
			         na, base_idx, nb);
			LuauStmt *s = stmt_new(LUAU_STMT_CALL, pc, pc_end);
			LuauExpr *raw = expr_new(LUAU_EXPR_RAW);
			if (s && raw) {
				raw->u.str = xstrdup(buf);
				s->u.call.expr = raw;
				sv_push(out, s);
			} else {
				stmt_free(s);
				expr_free(raw);
			}
		}
		return idx + 1;
	}

	case OP_NEWCLOSURE:
	case OP_DUPCLOSURE: {
		uint32_t cpid = UINT32_MAX;
		uint32_t ud = insn_u16_d(ins);
		if (ins->op == OP_NEWCLOSURE) {
			if (ctx->proto->children && ud < ctx->proto->sizep) {
				cpid = ctx->proto->children[ud];
			}
		} else {
			if (ctx->proto->consts && ud < ctx->proto->sizek && ctx->proto->consts[ud].tag == LUAU_CONST_CLOSURE) {
				cpid = ctx->proto->consts[ud].u.closure_id;
			}
		}
		/* Collect trailing OP_CAPTURE instructions to propagate upvalue names into child closure. */
		char (*cap_names)[64] = NULL;
		size_t cap_count = 0;
		size_t next_idx = idx + 1;
		while (next_idx < end && ctx->insns[next_idx].op == OP_CAPTURE) {
			mark_cov(ctx, next_idx, 1);
			next_idx++;
		}
		cap_count = next_idx - (idx + 1);
		if (cap_count > 256) cap_count = 256;
		if (cap_count > 0) {
			cap_names = (char (*)[64])calloc(cap_count, sizeof(*cap_names));
			if (cap_names) {
				for (size_t k = 0; k < cap_count; k++) {
					const LuauInsn *ci = &ctx->insns[idx + 1 + k];
					char tmp[64];
					const char *nm = NULL;
					if (ci->a == 0 || ci->a == 1) {
						nm = get_reg_name(ctx, ci->b, pc, tmp, sizeof(tmp));
					} else if (ci->a == 2) {
						nm = get_upval_name(ctx, ci->b, tmp, sizeof(tmp));
					}
					if (nm && luau_is_valid_ident(nm) && !is_synthetic_name(nm)) {
						snprintf(cap_names[k], sizeof(cap_names[k]), "%s", nm);
					}
				}
			}
		}
		if (cpid < ctx->bc->proto_count && ctx->depth < 16) {
			LuauProtoLift *cpl =
			    lift_proto(ctx->bc, cpid, ctx->res, ctx->depth + 1, (const char (*)[64])cap_names, cap_count);
			free(cap_names);
			if (cpl) {
				LuauExpr *cl = expr_new(LUAU_EXPR_CLOSURE);
				if (cl) {
					cl->u.closure.proto = cpl;
					cl->u.closure.proto_id = cpid;
					cl->u.closure.is_dup = (ins->op == OP_DUPCLOSURE);
					mark_cov(ctx, idx, 1);
					emit_local(out, ctx, ins->a, cl, pc, pc_end);
				} else {
					proto_lift_free(cpl);
				}
				return next_idx;
			}
		} else {
			free(cap_names);
		}
		mark_cov(ctx, idx, 2);
		record_reason(ctx->res, "closure depth limit or invalid proto id");
		LuauExpr *raw = expr_new(LUAU_EXPR_RAW);
		if (raw) {
			char buf[64];
			snprintf(buf, sizeof(buf), "function() --[[ proto_%u ]] end", cpid);
			raw->u.str = xstrdup(buf);
		}
		emit_local(out, ctx, ins->a, raw, pc, pc_end);
		if (out->count > 0) out->items[out->count - 1]->note = xstrdup("closure depth limit or invalid proto id");
		return next_idx;
	}

	case OP_NAMECALL: {
		const char *meth = const_str(ctx, ins->aux);
		ctx->nc[ins->a].active = 1;
		ctx->nc[ins->a].obj_reg = ins->b;
		snprintf(ctx->nc[ins->a].method, sizeof(ctx->nc[0].method), "%s", meth ? meth : "");
		if (ins->a < 255u) ctx->nc[ins->a + 1u].active = 0;
		if (ctx->open_top_valid && (ctx->open_top_reg == ins->a || ctx->open_top_reg == (uint32_t)ins->a + 1u)) {
			ctx->open_top_valid = 0;
		}
		mark_cov(ctx, idx, 1);
		return idx + 1;
	}

	case OP_CALL: {
		LuauExpr *ce = NULL;
		uint32_t arg_base = 0;
		if (ctx->nc[ins->a].active) {
			ce = expr_new(LUAU_EXPR_NAMECALL);
			if (ce) {
				ce->u.call.func = make_var(ctx, ctx->nc[ins->a].obj_reg, pc);
				ce->u.call.method = xstrdup(ctx->nc[ins->a].method);
			}
			ctx->nc[ins->a].active = 0;
			arg_base = (uint32_t)ins->a + 2u;
		} else {
			ce = expr_new(LUAU_EXPR_CALL);
			if (ce) ce->u.call.func = make_var(ctx, ins->a, pc);
			arg_base = (uint32_t)ins->a + 1u;
		}
		if (ce) {
			if (ins->b == 0) {
				if (ctx->open_top_valid && (uint32_t)ctx->open_top_reg >= arg_base && arg_base < 256u) {
					size_t nfixed = (size_t)((uint32_t)ctx->open_top_reg - arg_base);
					size_t argc = nfixed + 1;
					ce->u.call.args = (LuauExpr **)malloc(argc * sizeof(LuauExpr *));
					if (ce->u.call.args) {
						ce->u.call.argc = argc;
						for (size_t i = 0; i < nfixed; i++) {
							ce->u.call.args[i] = make_var(ctx, (uint8_t)(arg_base + i), pc);
						}
						ce->u.call.args[nfixed] = ctx->open_top_is_vararg
						                              ? expr_new(LUAU_EXPR_VARARG)
						                              : make_var(ctx, ctx->open_top_reg, pc);
					}
				} else {
					ce->u.call.has_vararg = 1;
				}
				ctx->open_top_valid = 0;
			} else {
				uint32_t min_b = (ce->kind == LUAU_EXPR_NAMECALL) ? 2u : 1u;
				if ((uint32_t)ins->b > min_b && arg_base < 256u) {
					size_t argc = (size_t)((uint32_t)ins->b - min_b);
					size_t max_argc = (size_t)(256u - arg_base);
					if (argc > max_argc) argc = max_argc;
					ce->u.call.args = (LuauExpr **)malloc(argc * sizeof(LuauExpr *));
					if (ce->u.call.args) {
						ce->u.call.argc = argc;
						for (size_t i = 0; i < argc; i++) {
							ce->u.call.args[i] = make_var(ctx, (uint8_t)(arg_base + i), pc);
						}
					}
				}
			}
		}
		/* Recognize tail/multi-return idiom: CALL A, B, 0; RETURN A, 0 -> return f(...) */
		if (ins->c == 0 && idx + 1 < end && ctx->insns[idx + 1].op == OP_RETURN && ctx->insns[idx + 1].a == ins->a &&
		    ctx->insns[idx + 1].b == 0) {
			mark_cov(ctx, idx, 1);
			mark_cov(ctx, idx + 1, 1);
			LuauStmt *s = stmt_new(LUAU_STMT_RETURN, pc, ctx->insns[idx + 1].pc + ctx->insns[idx + 1].size);
			if (s) {
				s->u.ret.vals = (LuauExpr **)malloc(sizeof(LuauExpr *));
				if (s->u.ret.vals) {
					s->u.ret.vals[0] = ce;
					s->u.ret.count = 1;
					s->u.ret.multi_ret = 1;
				} else {
					expr_free(ce);
				}
				sv_push(out, s);
			} else {
				expr_free(ce);
			}
			return idx + 2;
		}
		/* Recognize variadic call chain: CALL A, B, 0; RETURN R, 0 where A >= R */
		if (ins->c == 0 && idx + 1 < end && ctx->insns[idx + 1].op == OP_RETURN && ctx->insns[idx + 1].b == 0 &&
		    ctx->insns[idx + 1].a <= ins->a) {
			mark_cov(ctx, idx, 1);
			mark_cov(ctx, idx + 1, 1);
			uint8_t rbase = ctx->insns[idx + 1].a;
			size_t nvals = (size_t)(ins->a - rbase) + 1;
			LuauStmt *s = stmt_new(LUAU_STMT_RETURN, pc, ctx->insns[idx + 1].pc + ctx->insns[idx + 1].size);
			if (s) {
				s->u.ret.vals = (LuauExpr **)malloc(nvals * sizeof(LuauExpr *));
				if (s->u.ret.vals) {
					s->u.ret.count = nvals;
					s->u.ret.multi_ret = 1;
					for (size_t i = 0; i < nvals - 1; i++) {
						s->u.ret.vals[i] = make_var(ctx, (uint8_t)(rbase + i), pc);
					}
					s->u.ret.vals[nvals - 1] = ce;
				} else {
					expr_free(ce);
				}
				sv_push(out, s);
			} else {
				expr_free(ce);
			}
			return idx + 2;
		}
		if (ins->c == 1) {
			ctx->open_top_valid = 0;
			mark_cov(ctx, idx, 1);
			LuauStmt *s = stmt_new(LUAU_STMT_CALL, pc, pc_end);
			if (s) {
				s->u.call.expr = ce;
				sv_push(out, s);
			} else {
				expr_free(ce);
			}
		} else if (ins->c == 2) {
			ctx->open_top_valid = 0;
			mark_cov(ctx, idx, 1);
			emit_local(out, ctx, ins->a, ce, pc, pc_end);
		} else if (ins->c > 2) {
			ctx->open_top_valid = 0;
			mark_cov(ctx, idx, 1);
			size_t nret = (size_t)(ins->c - 1);
			size_t max_nret = (size_t)(256u - (uint32_t)ins->a);
			if (nret > max_nret) nret = max_nret;
			for (size_t i = 0; i < nret; i++) ctx->nc[ins->a + i].active = 0;
			LuauStmt *s = stmt_new(LUAU_STMT_LOCAL, pc, pc_end);
			if (s) {
				s->u.assign.lhs = (LuauExpr **)malloc(nret * sizeof(LuauExpr *));
				s->u.assign.rhs = (LuauExpr **)malloc(sizeof(LuauExpr *));
				if (s->u.assign.lhs && s->u.assign.rhs) {
					s->u.assign.lhs_count = nret;
					for (size_t i = 0; i < nret; i++) s->u.assign.lhs[i] = make_var(ctx, (uint8_t)(ins->a + i), pc);
					s->u.assign.rhs[0] = ce;
					s->u.assign.rhs_count = 1;
					sv_push(out, s);
				} else {
					free(s->u.assign.lhs);
					free(s->u.assign.rhs);
					free(s);
					expr_free(ce);
				}
			} else {
				expr_free(ce);
			}
		} else {
			/* Open-top call (c == 0) whose result feeds a subsequent CALL(..., b=0),
			 * SETLIST(..., c=0), or RETURN(..., b=0), possibly separated by setup ops
			 * (e.g. NAMECALL, GETIMPORT, GETGLOBAL, MOVE, GETTABLEKS, FASTCALL*). */
			int feeds_consumer = 0;
			for (size_t k = 1; k <= 6 && idx + k < end; k++) {
				uint8_t nok = ctx->insns[idx + k].op;
				if ((nok == OP_CALL && ctx->insns[idx + k].b == 0) ||
				    (nok == OP_RETURN && ctx->insns[idx + k].b == 0) ||
				    (nok == OP_SETLIST && ctx->insns[idx + k].c == 0)) {
					feeds_consumer = 1;
					break;
				}
				if (nok != OP_NAMECALL && nok != OP_GETIMPORT && nok != OP_GETGLOBAL && nok != OP_MOVE &&
				    nok != OP_GETTABLEKS && nok != OP_GETUPVAL && nok != OP_GETTABLE && nok != OP_GETTABLEN &&
				    nok != OP_LOADK && nok != OP_LOADKX && nok != OP_LOADN && nok != OP_LOADB && nok != OP_LOADNIL &&
				    nok != OP_FASTCALL && nok != OP_FASTCALL1 && nok != OP_FASTCALL2 && nok != OP_FASTCALL2K &&
				    nok != OP_FASTCALL3) {
					break;
				}
			}
			if (feeds_consumer) {
				mark_cov(ctx, idx, 1);
				emit_local(out, ctx, ins->a, ce, pc, pc_end);
			} else {
				mark_cov(ctx, idx, 2);
				record_reason(ctx->res, "CALL multi-return");
				emit_local(out, ctx, ins->a, ce, pc, pc_end);
				if (out->count > 0) out->items[out->count - 1]->note = xstrdup("CALL multi-return");
			}
			ctx->open_top_valid = 1;
			ctx->open_top_reg = ins->a;
			ctx->open_top_is_vararg = 0;
		}
		return idx + 1;
	}

	case OP_RETURN: {
		LuauStmt *s = stmt_new(LUAU_STMT_RETURN, pc, pc_end);
		if (!s) {
			mark_cov(ctx, idx, 1);
			return idx + 1;
		}
		if (ins->b == 1) {
			mark_cov(ctx, idx, 1);
		} else if (ins->b == 0) {
			if (ctx->open_top_valid && ctx->open_top_reg >= ins->a) {
				mark_cov(ctx, idx, 1);
				size_t nfixed = (size_t)(ctx->open_top_reg - ins->a);
				size_t nvals = nfixed + 1;
				s->u.ret.vals = (LuauExpr **)malloc(nvals * sizeof(LuauExpr *));
				if (s->u.ret.vals) {
					s->u.ret.count = nvals;
					for (size_t i = 0; i < nfixed; i++) {
						s->u.ret.vals[i] = make_var(ctx, (uint8_t)(ins->a + i), pc);
					}
					s->u.ret.vals[nfixed] =
					    ctx->open_top_is_vararg ? expr_new(LUAU_EXPR_VARARG) : make_var(ctx, ctx->open_top_reg, pc);
				}
				s->u.ret.multi_ret = 1;
				ctx->open_top_valid = 0;
			} else {
				mark_cov(ctx, idx, 2);
				record_reason(ctx->res, "RETURN multi-value");
				s->u.ret.vals = (LuauExpr **)malloc(sizeof(LuauExpr *));
				if (s->u.ret.vals) {
					s->u.ret.vals[0] = make_var(ctx, ins->a, pc);
					s->u.ret.count = 1;
				}
				s->u.ret.multi_ret = 1;
				s->note = xstrdup("RETURN multi-value");
			}
		} else {
			mark_cov(ctx, idx, 1);
			size_t n = (size_t)(ins->b - 1);
			size_t max_n = (size_t)(256u - (uint32_t)ins->a);
			if (n > max_n) n = max_n;
			s->u.ret.vals = (LuauExpr **)malloc(n * sizeof(LuauExpr *));
			if (s->u.ret.vals) {
				s->u.ret.count = n;
				for (size_t i = 0; i < n; i++) s->u.ret.vals[i] = make_var(ctx, (uint8_t)(ins->a + i), pc);
			}
		}
		sv_push(out, s);
		return idx + 1;
	}

	case OP_ADD:
	case OP_SUB:
	case OP_MUL:
	case OP_DIV:
	case OP_MOD:
	case OP_POW:
	case OP_IDIV:
	case OP_AND:
	case OP_OR: {
		const char *op = "+";
		switch (ins->op) {
		case OP_ADD:
			op = "+";
			break;
		case OP_SUB:
			op = "-";
			break;
		case OP_MUL:
			op = "*";
			break;
		case OP_DIV:
			op = "/";
			break;
		case OP_MOD:
			op = "%";
			break;
		case OP_POW:
			op = "^";
			break;
		case OP_IDIV:
			op = "//";
			break;
		case OP_AND:
			op = "and";
			break;
		case OP_OR:
			op = "or";
			break;
		}
		LuauExpr *e = expr_new(LUAU_EXPR_BINOP);
		if (e) {
			e->u.binop.op = op;
			e->u.binop.lhs = make_var(ctx, ins->b, pc);
			e->u.binop.rhs = make_var(ctx, ins->c, pc);
		}
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_ADDK:
	case OP_SUBK:
	case OP_MULK:
	case OP_DIVK:
	case OP_MODK:
	case OP_POWK:
	case OP_IDIVK:
	case OP_ANDK:
	case OP_ORK: {
		const char *op = "+";
		switch (ins->op) {
		case OP_ADDK:
			op = "+";
			break;
		case OP_SUBK:
			op = "-";
			break;
		case OP_MULK:
			op = "*";
			break;
		case OP_DIVK:
			op = "/";
			break;
		case OP_MODK:
			op = "%";
			break;
		case OP_POWK:
			op = "^";
			break;
		case OP_IDIVK:
			op = "//";
			break;
		case OP_ANDK:
			op = "and";
			break;
		case OP_ORK:
			op = "or";
			break;
		}
		LuauExpr *e = expr_new(LUAU_EXPR_BINOP);
		if (e) {
			e->u.binop.op = op;
			e->u.binop.lhs = make_var(ctx, ins->b, pc);
			e->u.binop.rhs = const_to_expr(ctx, ins->c, 0);
		}
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_SUBRK:
	case OP_DIVRK: {
		LuauExpr *e = expr_new(LUAU_EXPR_BINOP);
		if (e) {
			e->u.binop.op = (ins->op == OP_SUBRK) ? "-" : "/";
			e->u.binop.lhs = const_to_expr(ctx, ins->b, 0);
			e->u.binop.rhs = make_var(ctx, ins->c, pc);
		}
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_CONCAT: {
		LuauExpr *e = expr_new(LUAU_EXPR_CONCAT);
		if (e) {
			size_t n = ins->c >= ins->b ? (size_t)(ins->c - ins->b + 1) : 0;
			if (n > 0) {
				e->u.concat.parts = (LuauExpr **)malloc(n * sizeof(LuauExpr *));
				if (e->u.concat.parts) {
					e->u.concat.count = n;
					for (size_t i = 0; i < n; i++) {
						e->u.concat.parts[i] = make_var(ctx, (uint8_t)(ins->b + i), pc);
					}
				}
			}
		}
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_NOT:
	case OP_MINUS:
	case OP_LENGTH: {
		LuauExpr *e = expr_new(LUAU_EXPR_UNOP);
		if (e) {
			e->u.unop.op = (ins->op == OP_NOT) ? "not " : (ins->op == OP_MINUS ? "-" : "#");
			e->u.unop.arg = make_var(ctx, ins->b, pc);
		}
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_GETVARARGS: {
		if (ins->b == 0) {
			mark_cov(ctx, idx, 1);
			emit_local(out, ctx, ins->a, expr_new(LUAU_EXPR_VARARG), pc, pc_end);
			ctx->open_top_valid = 1;
			ctx->open_top_reg = ins->a;
			ctx->open_top_is_vararg = 1;
		} else if (ins->b == 2) {
			mark_cov(ctx, idx, 1);
			emit_local(out, ctx, ins->a, expr_new(LUAU_EXPR_VARARG), pc, pc_end);
		} else if (ins->b > 2) {
			mark_cov(ctx, idx, 1);
			size_t nret = (size_t)(ins->b - 1);
			size_t max_nret = (size_t)(256u - (uint32_t)ins->a);
			if (nret > max_nret) nret = max_nret;
			for (size_t i = 0; i < nret; i++) ctx->nc[ins->a + i].active = 0;
			if (ctx->open_top_valid && ctx->open_top_reg >= ins->a && (size_t)(ctx->open_top_reg - ins->a) < nret) {
				ctx->open_top_valid = 0;
			}
			LuauStmt *s = stmt_new(LUAU_STMT_LOCAL, pc, pc_end);
			if (s) {
				s->u.assign.lhs = (LuauExpr **)malloc(nret * sizeof(LuauExpr *));
				s->u.assign.rhs = (LuauExpr **)malloc(sizeof(LuauExpr *));
				if (s->u.assign.lhs && s->u.assign.rhs) {
					s->u.assign.lhs_count = nret;
					for (size_t i = 0; i < nret; i++) s->u.assign.lhs[i] = make_var(ctx, (uint8_t)(ins->a + i), pc);
					s->u.assign.rhs[0] = expr_new(LUAU_EXPR_VARARG);
					s->u.assign.rhs_count = 1;
					sv_push(out, s);
				} else {
					free(s->u.assign.lhs);
					free(s->u.assign.rhs);
					free(s);
				}
			}
		} else {
			mark_cov(ctx, idx, 1);
		}
		return idx + 1;
	}

	case OP_FORNPREP: {
		if (ctx->pc_to_idx && target_pc >= 0 && (uint32_t)target_pc < ctx->proto->sizecode && ins->a <= 253u) {
			int32_t end_idx = ctx->pc_to_idx[target_pc];
			if (end_idx > (int32_t)idx && (size_t)end_idx <= end) {
				mark_cov(ctx, idx, 1);
				char tmp[64];
				uint32_t body_pc = (idx + 1 < ctx->insn_count) ? ctx->insns[idx + 1].pc : pc;
				size_t limit_idx = (size_t)end_idx;
				size_t next_idx = (size_t)end_idx;
				int64_t cont_pc = (int64_t)pc;
				int64_t break_pc = target_pc;
				if (limit_idx > idx + 1 && ctx->insns[limit_idx - 1].op == OP_FORNLOOP) {
					mark_cov(ctx, limit_idx - 1, 1);
					cont_pc = (int64_t)ctx->insns[limit_idx - 1].pc;
					limit_idx--;
				} else if (next_idx < end && ctx->insns[next_idx].op == OP_FORNLOOP) {
					const LuauInsn *fl = &ctx->insns[next_idx];
					mark_cov(ctx, next_idx, 1);
					cont_pc = (int64_t)fl->pc;
					break_pc = (int64_t)fl->pc + (int64_t)fl->size;
					next_idx++;
				}
				LuauStmt *s = stmt_new(LUAU_STMT_FOR_NUM, pc, (uint32_t)break_pc);
				if (s) {
					s->u.for_num.var = xstrdup(get_reg_name(ctx, (uint8_t)(ins->a + 2), body_pc, tmp, sizeof(tmp)));
					s->u.for_num.init = make_var(ctx, (uint8_t)(ins->a + 2), pc);
					s->u.for_num.limit = make_var(ctx, ins->a, pc);
					s->u.for_num.step = make_var(ctx, (uint8_t)(ins->a + 1), pc);
				}
				if (ctx->loop_depth < 32) {
					ctx->loops[ctx->loop_depth].start_pc = cont_pc;
					ctx->loops[ctx->loop_depth].end_pc = break_pc;
					ctx->loop_depth++;
				}
				StmtVec body = {0};
				lift_range(ctx, idx + 1, limit_idx, &body);
				if (ctx->loop_depth > 0) ctx->loop_depth--;
				if (s) {
					s->u.for_num.body = body.items;
					s->u.for_num.count = body.count;
					sv_push(out, s);
				} else {
					stmt_list_free(body.items, body.count);
				}
				return next_idx;
			}
		}
		char msg[96];
		snprintf(msg, sizeof(msg), "FORNPREP unstructured target pc=%lld", (long long)target_pc);
		emit_partial_msg(out, ctx, idx, "FORNPREP unstructured target", msg);
		return idx + 1;
	}

	case OP_FORGPREP:
	case OP_FORGPREP_INEXT:
	case OP_FORGPREP_NEXT: {
		if (ctx->pc_to_idx && target_pc >= 0 && (uint32_t)target_pc < ctx->proto->sizecode && ins->a <= 252u) {
			int32_t end_idx = ctx->pc_to_idx[target_pc];
			if (end_idx > (int32_t)idx && (size_t)end_idx <= end) {
				mark_cov(ctx, idx, 1);
				uint32_t body_pc = (idx + 1 < ctx->insn_count) ? ctx->insns[idx + 1].pc : pc;
				size_t next_idx = (size_t)end_idx;
				int has_forgloop = (next_idx < end && ctx->insns[next_idx].op == OP_FORGLOOP);
				size_t nvars = 2;
				int64_t break_pc = target_pc;
				if (has_forgloop) {
					const LuauInsn *gl = &ctx->insns[next_idx];
					uint32_t aux_n = gl->aux & 0xFFu;
					if (aux_n > 0) nvars = aux_n;
					break_pc = (int64_t)gl->pc + (int64_t)gl->size;
					mark_cov(ctx, next_idx, 1);
					next_idx++;
				}
				size_t max_vars = (size_t)(256u - ((uint32_t)ins->a + 3u));
				if (nvars > max_vars) nvars = max_vars;
				if (nvars == 0) nvars = 1;

				LuauStmt *s = stmt_new(LUAU_STMT_FOR_GEN, pc, (uint32_t)break_pc);
				if (s) {
					s->u.for_gen.var_count = nvars;
					s->u.for_gen.vars = (char **)calloc(nvars, sizeof(char *));
					if (s->u.for_gen.vars) {
						for (size_t k = 0; k < nvars; k++) {
							char tmp[64];
							s->u.for_gen.vars[k] =
							    xstrdup(get_reg_name(ctx, (uint8_t)(ins->a + 3 + k), body_pc, tmp, sizeof(tmp)));
						}
					} else {
						s->u.for_gen.var_count = 0;
					}
					if (ins->op == OP_FORGPREP_NEXT || ins->op == OP_FORGPREP_INEXT) {
						char t0[64], t1[64], t2[64], ibuf[224];
						const char *n0 = get_reg_name(ctx, ins->a, pc, t0, sizeof(t0));
						const char *n1 = get_reg_name(ctx, (uint8_t)(ins->a + 1), pc, t1, sizeof(t1));
						const char *n2 = get_reg_name(ctx, (uint8_t)(ins->a + 2), pc, t2, sizeof(t2));
						LuauExpr *raw = expr_new(LUAU_EXPR_RAW);
						if (raw) {
							snprintf(ibuf, sizeof(ibuf), "%s, %s, %s", n0, n1, n2);
							raw->u.str = xstrdup(ibuf);
						}
						s->u.for_gen.iter = raw;
					} else {
						s->u.for_gen.iter = make_var(ctx, ins->a, pc);
					}
				}
				if (ctx->loop_depth < 32) {
					ctx->loops[ctx->loop_depth].start_pc = target_pc;
					ctx->loops[ctx->loop_depth].end_pc = break_pc;
					ctx->loop_depth++;
				}
				StmtVec body = {0};
				lift_range(ctx, idx + 1, (size_t)end_idx, &body);
				if (ctx->loop_depth > 0) ctx->loop_depth--;
				if (s) {
					s->u.for_gen.body = body.items;
					s->u.for_gen.count = body.count;
					sv_push(out, s);
				} else {
					stmt_list_free(body.items, body.count);
				}
				return next_idx;
			}
		}
		char msg[96];
		snprintf(msg, sizeof(msg), "%s unstructured target pc=%lld", LUAU_OPCODE_TABLE[ins->op].name,
		         (long long)target_pc);
		emit_partial_msg(out, ctx, idx, "FORGPREP unstructured target", msg);
		return idx + 1;
	}

	default:
		break;
	}

	/* Truly unhandled opcode */
	char msg[128], reason[64];
	const char *opn = ins->op < LUAU_OPCODE_COUNT ? LUAU_OPCODE_TABLE[ins->op].name : "UNKNOWN";
	snprintf(msg, sizeof(msg), "unhandled opcode %s (op=%u) A=%u B=%u C=%u D=%d", opn, ins->op, ins->a, ins->b, ins->c,
	         ins->d);
	snprintf(reason, sizeof(reason), "unhandled opcode %s", opn);
	emit_partial_msg(out, ctx, idx, reason, msg);
	return idx + 1;
}

static size_t lift_range(LifterCtx *ctx, size_t start, size_t end, StmtVec *out) {
	size_t idx = start;
	while (idx < end && idx < ctx->insn_count) {
		idx = lift_stmt_at(ctx, idx, end, out);
	}
	return idx;
}

static LuauProtoLift *lift_proto(const LuauBytecode *bc, uint32_t pid, LuauLiftResult *res, int depth,
                                 const char (*upval_fb)[64], size_t upval_fb_count) {
	if (pid >= bc->proto_count) return NULL;
	const LuauProto *p = &bc->protos[pid];

	LifterCtx *ctx_p = (LifterCtx *)calloc(1, sizeof(LifterCtx));
	if (!ctx_p) return NULL;
	LifterCtx *ctx = ctx_p;
	ctx->bc = bc;
	ctx->proto = p;
	ctx->res = res;
	ctx->depth = depth;
	if (upval_fb && upval_fb_count > 0) {
		size_t n = upval_fb_count > 256 ? 256 : upval_fb_count;
		memcpy(ctx->upval_fallback, upval_fb, n * sizeof(ctx->upval_fallback[0]));
		ctx->upval_fallback_count = n;
	}

	if (luau_proto_decode_insns(p, bc->opcode_mode, &ctx->insns, &ctx->insn_count) != 0) {
		free(ctx_p);
		return NULL;
	}
	if (p->sizecode > 0) {
		ctx->pc_to_idx = (int32_t *)malloc((size_t)p->sizecode * sizeof(int32_t));
		if (ctx->pc_to_idx) {
			for (uint32_t i = 0; i < p->sizecode; i++) ctx->pc_to_idx[i] = -1;
			for (size_t i = 0; i < ctx->insn_count; i++) {
				if (ctx->insns[i].pc < p->sizecode) ctx->pc_to_idx[ctx->insns[i].pc] = (int32_t)i;
			}
		}
	}
	if (ctx->insn_count > 0) {
		ctx->cov = (uint8_t *)calloc(ctx->insn_count, 1);
	}

	/* Seed parameter and local names. */
	for (uint8_t i = 0; i < p->numparams; i++) {
		snprintf(ctx->reg_name[i], sizeof(ctx->reg_name[i]), "arg%u", (unsigned)i);
		ctx->reg_has_name[i] = 1;
	}
	for (uint32_t i = 0; i < p->nlocvars; i++) {
		const LuauLocVar *lv = &p->locvars[i];
		const char *nm = luau_bc_string(bc, lv->name_idx);
		if (!luau_is_valid_ident(nm)) continue;
		if (lv->start_pc == 0 && lv->reg < p->numparams) {
			snprintf(ctx->reg_name[lv->reg], sizeof(ctx->reg_name[0]), "%s", nm);
			ctx->reg_has_name[lv->reg] = 1;
		} else if (!ctx->reg_has_name[lv->reg]) {
			snprintf(ctx->reg_name[lv->reg], sizeof(ctx->reg_name[0]), "%s", nm);
			ctx->reg_has_name[lv->reg] = 1;
		}
	}

	StmtVec body = {0};
	lift_range(ctx, 0, ctx->insn_count, &body);

	LuauProtoLift *pl = (LuauProtoLift *)calloc(1, sizeof(LuauProtoLift));
	if (pl) {
		pl->proto_id = pid;
		pl->debugname = xstrdup(luau_bc_string(bc, p->debugname_idx));
		pl->param_count = p->numparams;
		pl->is_vararg = p->is_vararg != 0;
		if (p->numparams > 0) {
			pl->params = (char **)calloc(p->numparams, sizeof(char *));
			if (pl->params) {
				for (uint8_t i = 0; i < p->numparams; i++) {
					pl->params[i] = xstrdup(ctx->reg_name[i]);
				}
			} else {
				pl->param_count = 0;
			}
		}
		size_t nup = p->nupvalnames > p->nups ? p->nupvalnames : p->nups;
		if (nup > 256) nup = 256;
		pl->upval_count = nup;
		if (nup > 0) {
			pl->upval_names = (char **)calloc(nup, sizeof(char *));
			if (pl->upval_names) {
				for (size_t i = 0; i < nup; i++) {
					char tmp[64];
					pl->upval_names[i] = xstrdup(get_upval_name(ctx, (uint8_t)i, tmp, sizeof(tmp)));
				}
			} else {
				pl->upval_count = 0;
			}
		}
		pl->body = body.items;
		pl->body_count = body.count;
		pl->total_insns = ctx->insn_count;
		for (size_t i = 0; i < ctx->insn_count; i++) {
			uint8_t c = ctx->cov ? ctx->cov[i] : 0;
			if (c == 1) {
				pl->covered_insns++;
				res->covered_insns++;
			} else if (c == 2) {
				pl->partial_insns++;
				res->partial_insns++;
			} else {
				pl->uncovered_insns++;
				res->uncovered_insns++;
			}
		}
		res->total_insns += ctx->insn_count;
	} else {
		stmt_list_free(body.items, body.count);
	}

	free(ctx->insns);
	free(ctx->pc_to_idx);
	free(ctx->cov);
	free(ctx_p);
	return pl;
}

int luau_lift_bytecode(const LuauBytecode *bc, LuauLiftResult *out) {
	memset(out, 0, sizeof(*out));
	if (!bc || bc->proto_count == 0 || !bc->protos) {
		snprintf(out->error, sizeof(out->error), "no protos in bytecode");
		return -1;
	}
	if (bc->mainid >= bc->proto_count) {
		snprintf(out->error, sizeof(out->error), "invalid main proto id %u", bc->mainid);
		return -1;
	}
	out->version = bc->version;
	out->types_version = bc->types_version;
	out->opcode_mode = bc->opcode_mode;
	out->proto_count = bc->proto_count;
	out->mainid = bc->mainid;
	out->bytes_consumed = bc->bytes_consumed;
	out->bytes_total = bc->bytes_total;

	out->main_proto = lift_proto(bc, bc->mainid, out, 0, NULL, 0);
	if (!out->main_proto) {
		snprintf(out->error, sizeof(out->error), "failed to lift main proto %u", bc->mainid);
		return -1;
	}
	return 0;
}
