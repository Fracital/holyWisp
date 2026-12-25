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
	if (isnan(v)) {
		snprintf(buf, cap, "(0/0)");
	} else if (isinf(v)) {
		snprintf(buf, cap, "%s", v > 0 ? "math.huge" : "-math.huge");
	} else if (v == floor(v) && fabs(v) < 1e15) {
		snprintf(buf, cap, "%.0f", v == 0.0 ? 0.0 : v);
	} else {
		snprintf(buf, cap, "%.14g", v);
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
	char select_hint[256][32];
} LifterCtx;

static void record_reason(LuauLiftResult *res, const char *reason) {
	res->is_partial = 1;
	for (size_t i = 0; i < res->reason_count; i++) {
		if (strcmp(res->reasons[i].reason, reason) == 0) {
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
	snprintf(r->reason, sizeof(r->reason), "%s", reason);
	r->count = 1;
}

static void mark_cov(LifterCtx *ctx, size_t idx, uint8_t state) {
	if (idx >= ctx->insn_count) return;
	if (state > ctx->cov[idx]) ctx->cov[idx] = state;
}

static const char *get_reg_name(const LifterCtx *ctx, uint8_t r, uint32_t pc, char *tmp, size_t cap) {
	/* Prefer live locvar matching [start_pc, end_pc). */
	for (uint32_t i = 0; i < ctx->proto->nlocvars; i++) {
		const LuauLocVar *lv = &ctx->proto->locvars[i];
		if (lv->reg == r && pc >= lv->start_pc && pc <= lv->end_pc) {
			const char *nm = luau_bc_string(ctx->bc, lv->name_idx);
			if (luau_is_valid_ident(nm)) return nm;
		}
	}
	if (ctx->reg_has_name[r]) return ctx->reg_name[r];
	snprintf(tmp, cap, "v%u", (unsigned)r);
	return tmp;
}

static const char *get_upval_name(const LifterCtx *ctx, uint8_t u, char *tmp, size_t cap) {
	if (u < ctx->proto->nupvalnames) {
		const char *nm = luau_bc_string(ctx->bc, ctx->proto->upvalnames[u]);
		if (luau_is_valid_ident(nm)) return nm;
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
	uint32_t ids[3] = {(iid >> 20) & 0x3FFu, (iid >> 10) & 0x3FFu, iid & 0x3FFu};
	char buf[256];
	size_t pos = 0;
	buf[0] = '\0';
	for (uint32_t k = 0; k < cnt && k < 3; k++) {
		if (k > 0 && pos + 1 < sizeof(buf)) buf[pos++] = '.';
		uint32_t idx = ids[k];
		if (idx < ctx->proto->sizek && ctx->proto->consts[idx].tag == LUAU_CONST_STR) {
			const char *s = luau_bc_string(ctx->bc, ctx->proto->consts[idx].u.str_idx);
			pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%s", s);
		} else {
			pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "k[%u]", idx);
		}
		if (pos >= sizeof(buf) - 1) break;
	}
	return xstrdup(buf);
}

static LuauExpr *const_to_expr(const LifterCtx *ctx, uint32_t kidx, int depth) {
	if (kidx >= ctx->proto->sizek || depth > 4) {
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
		if (c->u.tbl.len > 0) {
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
		if (c->u.tbl_const.len > 0) {
			e->u.table.entries = (LuauTableEntry *)calloc(c->u.tbl_const.len, sizeof(LuauTableEntry));
			if (e->u.table.entries) {
				e->u.table.count = c->u.tbl_const.len;
				for (uint32_t i = 0; i < c->u.tbl_const.len; i++) {
					e->u.table.entries[i].key = const_to_expr(ctx, c->u.tbl_const.pairs[i].key_idx, depth + 1);
					e->u.table.entries[i].val = const_to_expr(ctx, c->u.tbl_const.pairs[i].val_idx, depth + 1);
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
	if (kidx < ctx->proto->sizek && ctx->proto->consts[kidx].tag == LUAU_CONST_STR) {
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

static LuauExpr *build_cond(const LifterCtx *ctx, const LuauInsn *ins, int invert) {
	LuauExpr *a = make_var(ctx, ins->a, ins->pc);
	if (ins->op == OP_JUMPIF) {
		if (invert) {
			LuauExpr *u = expr_new(LUAU_EXPR_UNOP);
			u->u.unop.op = "not ";
			u->u.unop.arg = a;
			return u;
		}
		return a;
	}
	if (ins->op == OP_JUMPIFNOT) {
		if (!invert) {
			LuauExpr *u = expr_new(LUAU_EXPR_UNOP);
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
		op = invert ? "~=" : "==";
		break;
	case OP_JUMPIFNOTEQ:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = invert ? "==" : "~=";
		break;
	case OP_JUMPIFLT:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = "<";
		use_not = invert;
		break;
	case OP_JUMPIFLE:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = "<=";
		use_not = invert;
		break;
	case OP_JUMPIFNOTLT:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = "<";
		use_not = !invert;
		break;
	case OP_JUMPIFNOTLE:
		rhs = make_var(ctx, (uint8_t)(ins->aux & 0xFFu), ins->pc);
		op = "<=";
		use_not = !invert;
		break;
	case OP_JUMPXEQKNIL: {
		int is_not = (ins->aux & 0x80000000u) != 0;
		rhs = expr_new(LUAU_EXPR_NIL);
		op = (is_not ^ invert) ? "~=" : "==";
		break;
	}
	case OP_JUMPXEQKB: {
		int is_not = (ins->aux & 0x80000000u) != 0;
		rhs = expr_new(LUAU_EXPR_BOOL);
		rhs->u.b = (ins->aux & 1u) != 0;
		op = (is_not ^ invert) ? "~=" : "==";
		break;
	}
	case OP_JUMPXEQKN:
	case OP_JUMPXEQKS: {
		int is_not = (ins->aux & 0x80000000u) != 0;
		rhs = const_to_expr(ctx, ins->aux & 0xFFFFFFu, 0);
		op = (is_not ^ invert) ? "~=" : "==";
		break;
	}
	default:
		expr_free(a);
		return expr_new(LUAU_EXPR_BOOL);
	}
	LuauExpr *b = expr_new(LUAU_EXPR_BINOP);
	b->u.binop.op = op;
	b->u.binop.lhs = a;
	b->u.binop.rhs = rhs;
	if (use_not) {
		LuauExpr *u = expr_new(LUAU_EXPR_UNOP);
		u->u.unop.op = "not ";
		u->u.unop.arg = b;
		return u;
	}
	return b;
}

static LuauProtoLift *lift_proto(const LuauBytecode *bc, uint32_t pid, LuauLiftResult *res, int depth);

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

	/* Check innermost and all enclosing loops for break / continue edges. */
	for (int d = ctx->loop_depth - 1; d >= 0; d--) {
		if (target_pc == ctx->loops[d].end_pc) return EDGE_LOOP_BREAK;
		if (target_pc == ctx->loops[d].start_pc) return EDGE_LOOP_CONTINUE;
	}

	if (target_pc >= 0 && (uint32_t)target_pc < ctx->proto->sizecode) {
		int32_t t_idx = ctx->pc_to_idx[target_pc];
		*out_tidx = t_idx;
		if (t_idx >= 0 && (size_t)t_idx < ctx->insn_count) {
			if (!is_cond && t_idx > (int32_t)idx && ctx->insns[t_idx].op == OP_RETURN) {
				return EDGE_FORWARD_RETURN;
			}
			if (is_cond && t_idx > (int32_t)idx + 1 && (size_t)t_idx <= end) {
				const LuauInsn *last = &ctx->insns[t_idx - 1];
				if (last->op == OP_JUMPBACK && luau_insn_target_pc(last) == (int64_t)pc) {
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
			LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, pc_end);
			s->u.if_stmt.branch_count = 1;
			s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
			s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 1);
			s->u.if_stmt.branches[0].body = (LuauStmt **)malloc(sizeof(LuauStmt *));
			s->u.if_stmt.branches[0].body[0] = stmt_new(LUAU_STMT_BREAK, pc, pc_end);
			s->u.if_stmt.branches[0].count = 1;
			sv_push(out, s);
		}
		return idx + 1;

	case EDGE_LOOP_CONTINUE:
		mark_cov(ctx, idx, 1);
		if (!is_cond) {
			sv_push(out, stmt_new(LUAU_STMT_CONTINUE, pc, pc_end));
		} else {
			LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, pc_end);
			s->u.if_stmt.branch_count = 1;
			s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
			s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 1);
			s->u.if_stmt.branches[0].body = (LuauStmt **)malloc(sizeof(LuauStmt *));
			s->u.if_stmt.branches[0].body[0] = stmt_new(LUAU_STMT_CONTINUE, pc, pc_end);
			s->u.if_stmt.branches[0].count = 1;
			sv_push(out, s);
		}
		return idx + 1;

	case EDGE_FORWARD_RETURN: {
		/* Forward unconditional jump landing directly on a RETURN: emit that return cleanly. */
		mark_cov(ctx, idx, 1);
		const LuauInsn *ret = &ctx->insns[t_idx];
		LuauStmt *s = stmt_new(LUAU_STMT_RETURN, pc, ret->pc + ret->size);
		if (ret->b > 1) {
			size_t n = (size_t)(ret->b - 1);
			s->u.ret.vals = (LuauExpr **)malloc(n * sizeof(LuauExpr *));
			s->u.ret.count = n;
			for (size_t i = 0; i < n; i++) s->u.ret.vals[i] = make_var(ctx, (uint8_t)(ret->a + i), ret->pc);
		}
		sv_push(out, s);
		return idx + 1;
	}

	case EDGE_WHILE_LOOP: {
		mark_cov(ctx, idx, 1);
		mark_cov(ctx, (size_t)t_idx - 1, 1);
		LuauStmt *s = stmt_new(LUAU_STMT_WHILE, pc, (uint32_t)target_pc);
		s->u.loop.cond = build_cond(ctx, ins, 0);
		if (ctx->loop_depth < 32) {
			ctx->loops[ctx->loop_depth].start_pc = (int64_t)pc;
			ctx->loops[ctx->loop_depth].end_pc = target_pc;
			ctx->loop_depth++;
		}
		StmtVec body = {0};
		lift_range(ctx, idx + 1, (size_t)t_idx - 1, &body);
		if (ctx->loop_depth > 0) ctx->loop_depth--;
		s->u.loop.body = body.items;
		s->u.loop.count = body.count;
		sv_push(out, s);
		return (size_t)t_idx;
	}

	case EDGE_COND_IF_ELSE: {
		mark_cov(ctx, idx, 1);
		LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, (uint32_t)target_pc);
		s->u.if_stmt.branch_count = 1;
		s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
		s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 0);
		size_t then_end = (size_t)t_idx;
		size_t else_end = 0;
		const LuauInsn *tj = &ctx->insns[t_idx - 1];
		if (tj->op == OP_JUMP || tj->op == OP_JUMPX) {
			int64_t jt = luau_insn_target_pc(tj);
			if (jt >= 0 && (uint32_t)jt < ctx->proto->sizecode) {
				int32_t eidx = ctx->pc_to_idx[jt];
				if (eidx > t_idx && (size_t)eidx <= end) {
					mark_cov(ctx, (size_t)t_idx - 1, 1);
					then_end = (size_t)t_idx - 1;
					else_end = (size_t)eidx;
				}
			}
		}
		StmtVec then_body = {0};
		lift_range(ctx, idx + 1, then_end, &then_body);
		s->u.if_stmt.branches[0].body = then_body.items;
		s->u.if_stmt.branches[0].count = then_body.count;
		if (else_end > (size_t)t_idx) {
			StmtVec else_body = {0};
			lift_range(ctx, (size_t)t_idx, else_end, &else_body);
			if (else_body.count == 1 && else_body.items[0]->kind == LUAU_STMT_IF) {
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
			} else {
				s->u.if_stmt.else_body = else_body.items;
				s->u.if_stmt.else_count = else_body.count;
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
		LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, (uint32_t)target_pc);
		s->u.if_stmt.branch_count = 1;
		s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
		s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 0);
		StmtVec body = {0};
		lift_range(ctx, idx + 1, end, &body);
		s->u.if_stmt.branches[0].body = body.items;
		s->u.if_stmt.branches[0].count = body.count;
		sv_push(out, s);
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
		LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, pc_end);
		s->u.if_stmt.branch_count = 1;
		s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
		s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 1);
		char note[96], reason[64];
		snprintf(note, sizeof(note), "unstructured jump to pc=%lld", (long long)target_pc);
		snprintf(reason, sizeof(reason), "unstructured %s", opn);
		s->note = xstrdup(note);
		mark_cov(ctx, idx, 2);
		record_reason(ctx->res, reason);
		sv_push(out, s);
		return idx + 1;
	}
	}
}

static size_t lift_stmt_at(LifterCtx *ctx, size_t idx, size_t end, StmtVec *out) {
	const LuauInsn *ins = &ctx->insns[idx];
	uint32_t pc = ins->pc;
	uint32_t pc_end = pc + ins->size;
	int64_t target_pc = luau_insn_target_pc(ins);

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
	case OP_FASTCALL:
	case OP_FASTCALL1:
	case OP_FASTCALL2:
	case OP_FASTCALL2K:
	case OP_FASTCALL3:
	case OP_FORNLOOP:
	case OP_FORGLOOP:
		mark_cov(ctx, idx, 1);
		return idx + 1;

	case OP_LOADNIL:
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, expr_new(LUAU_EXPR_NIL), pc, pc_end);
		return idx + 1;

	case OP_LOADB: {
		/* Recognize Luau boolean materialization: LOADB A, 0, +1; LOADB A, 1, 0
		 * (including when LOADB A, 0, +1 sits at the end of a branch block). */
		LuauExpr *b = expr_new(LUAU_EXPR_BOOL);
		b->u.b = ins->b != 0;
		if (ins->c == 1 && idx + 1 < end && ctx->insns[idx + 1].op == OP_LOADB && ctx->insns[idx + 1].a == ins->a &&
		    ctx->insns[idx + 1].c == 0) {
			mark_cov(ctx, idx, 1);
			mark_cov(ctx, idx + 1, 1);
			emit_local(out, ctx, ins->a, b, pc, pc_end);
			return idx + 2;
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
		n->u.iv = ins->d;
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, n, pc, pc_end);
		return idx + 1;
	}

	case OP_LOADK:
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, const_to_expr(ctx, (uint32_t)ins->d, 0), pc, pc_end);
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
			e->u.str = xstrdup(g);
			if (strcmp(g, "select") == 0)
				snprintf(ctx->select_hint[ins->a], sizeof(ctx->select_hint[0]), "select");
			else
				ctx->select_hint[ins->a][0] = '\0';
			emit_local(out, ctx, ins->a, e, pc, pc_end);
		} else {
			LuauExpr *gvar = expr_new(LUAU_EXPR_GLOBAL);
			gvar->u.str = xstrdup("_G");
			LuauExpr *idx_e = expr_new(LUAU_EXPR_INDEX);
			idx_e->u.index.obj = gvar;
			idx_e->u.index.key = const_to_expr(ctx, ins->aux, 0);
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
			lhs->u.str = xstrdup(g);
		} else {
			LuauExpr *gvar = expr_new(LUAU_EXPR_GLOBAL);
			gvar->u.str = xstrdup("_G");
			lhs = expr_new(LUAU_EXPR_INDEX);
			lhs->u.index.obj = gvar;
			lhs->u.index.key = const_to_expr(ctx, ins->aux, 0);
		}
		emit_assign(out, lhs, make_var(ctx, ins->a, pc), pc, pc_end);
		return idx + 1;
	}

	case OP_GETUPVAL: {
		char tmp[64];
		LuauExpr *u = expr_new(LUAU_EXPR_UPVAL);
		u->u.str = xstrdup(get_upval_name(ctx, ins->b, tmp, sizeof(tmp)));
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, u, pc, pc_end);
		return idx + 1;
	}

	case OP_SETUPVAL: {
		char tmp[64];
		LuauExpr *u = expr_new(LUAU_EXPR_UPVAL);
		u->u.str = xstrdup(get_upval_name(ctx, ins->b, tmp, sizeof(tmp)));
		mark_cov(ctx, idx, 1);
		emit_assign(out, u, make_var(ctx, ins->a, pc), pc, pc_end);
		return idx + 1;
	}

	case OP_GETIMPORT: {
		char *imp = resolve_import_str(ctx, ins->aux);
		LuauExpr *e = expr_new(LUAU_EXPR_IMPORT);
		e->u.str = imp;
		if (imp && strcmp(imp, "select") == 0) {
			snprintf(ctx->select_hint[ins->a], sizeof(ctx->select_hint[0]), "select");
		} else {
			ctx->select_hint[ins->a][0] = '\0';
		}
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_GETTABLE: {
		LuauExpr *e = expr_new(LUAU_EXPR_INDEX);
		e->u.index.obj = make_var(ctx, ins->b, pc);
		e->u.index.key = make_var(ctx, ins->c, pc);
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_SETTABLE: {
		LuauExpr *lhs = expr_new(LUAU_EXPR_INDEX);
		lhs->u.index.obj = make_var(ctx, ins->b, pc);
		lhs->u.index.key = make_var(ctx, ins->c, pc);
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
		e->u.index.obj = make_var(ctx, ins->b, pc);
		LuauExpr *k = expr_new(LUAU_EXPR_INT);
		k->u.iv = (int64_t)ins->c + 1;
		e->u.index.key = k;
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_SETTABLEN: {
		LuauExpr *lhs = expr_new(LUAU_EXPR_INDEX);
		lhs->u.index.obj = make_var(ctx, ins->b, pc);
		LuauExpr *k = expr_new(LUAU_EXPR_INT);
		k->u.iv = (int64_t)ins->c + 1;
		lhs->u.index.key = k;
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
		emit_local(out, ctx, ins->a, const_to_expr(ctx, (uint32_t)ins->d, 0), pc, pc_end);
		return idx + 1;

	case OP_SETLIST: {
		int cnt = ins->c > 0 ? (int)ins->c - 1 : 0;
		if (cnt > 0) {
			mark_cov(ctx, idx, 1);
			for (int k = 0; k < cnt; k++) {
				LuauExpr *lhs = expr_new(LUAU_EXPR_INDEX);
				lhs->u.index.obj = make_var(ctx, ins->a, pc);
				LuauExpr *idx_e = expr_new(LUAU_EXPR_INT);
				idx_e->u.iv = (int64_t)ins->aux + k;
				lhs->u.index.key = idx_e;
				emit_assign(out, lhs, make_var(ctx, (uint8_t)(ins->b + k), pc), pc, pc_end);
			}
		} else {
			/* Variable-count SETLIST (c == 0): append runtime values starting at aux index. */
			mark_cov(ctx, idx, 1);
			char tmp[64], buf[192];
			snprintf(buf, sizeof(buf), "for __i = 1, select(\"#\", %s) do %s[%u + __i - 1] = select(__i, %s) end",
			         get_reg_name(ctx, ins->b, pc, tmp, sizeof(tmp)), get_reg_name(ctx, ins->a, pc, tmp, sizeof(tmp)),
			         ins->aux, get_reg_name(ctx, ins->b, pc, tmp, sizeof(tmp)));
			LuauStmt *s = stmt_new(LUAU_STMT_CALL, pc, pc_end);
			LuauExpr *raw = expr_new(LUAU_EXPR_RAW);
			raw->u.str = xstrdup(buf);
			s->u.call.expr = raw;
			sv_push(out, s);
		}
		return idx + 1;
	}

	case OP_NEWCLOSURE:
	case OP_DUPCLOSURE: {
		uint32_t cpid = UINT32_MAX;
		if (ins->op == OP_NEWCLOSURE) {
			if (ins->d >= 0 && (uint32_t)ins->d < ctx->proto->sizep) {
				cpid = ctx->proto->children[ins->d];
			}
		} else {
			if (ins->d >= 0 && (uint32_t)ins->d < ctx->proto->sizek &&
			    ctx->proto->consts[ins->d].tag == LUAU_CONST_CLOSURE) {
				cpid = ctx->proto->consts[ins->d].u.closure_id;
			}
		}
		if (cpid < ctx->bc->proto_count && ctx->depth < 6) {
			LuauProtoLift *cpl = lift_proto(ctx->bc, cpid, ctx->res, ctx->depth + 1);
			if (cpl) {
				LuauExpr *cl = expr_new(LUAU_EXPR_CLOSURE);
				cl->u.closure.proto = cpl;
				cl->u.closure.proto_id = cpid;
				cl->u.closure.is_dup = (ins->op == OP_DUPCLOSURE);
				mark_cov(ctx, idx, 1);
				emit_local(out, ctx, ins->a, cl, pc, pc_end);
				return idx + 1;
			}
		}
		mark_cov(ctx, idx, 2);
		record_reason(ctx->res, "closure depth limit or invalid proto id");
		LuauExpr *raw = expr_new(LUAU_EXPR_RAW);
		char buf[64];
		snprintf(buf, sizeof(buf), "function() --[[ proto_%u ]] end", cpid);
		raw->u.str = xstrdup(buf);
		emit_local(out, ctx, ins->a, raw, pc, pc_end);
		if (out->count > 0) out->items[out->count - 1]->note = xstrdup("closure depth limit or invalid proto id");
		return idx + 1;
	}

	case OP_NAMECALL: {
		const char *meth = const_str(ctx, ins->aux);
		ctx->nc[ins->a].active = 1;
		ctx->nc[ins->a].obj_reg = ins->b;
		snprintf(ctx->nc[ins->a].method, sizeof(ctx->nc[0].method), "%s", meth ? meth : "");
		mark_cov(ctx, idx, 1);
		return idx + 1;
	}

	case OP_CALL: {
		LuauExpr *ce = NULL;
		if (ctx->nc[ins->a].active) {
			ce = expr_new(LUAU_EXPR_NAMECALL);
			ce->u.call.func = make_var(ctx, ctx->nc[ins->a].obj_reg, pc);
			ce->u.call.method = xstrdup(ctx->nc[ins->a].method);
			ctx->nc[ins->a].active = 0;
			if (ins->b == 0) {
				ce->u.call.has_vararg = 1;
			} else if (ins->b > 2) {
				size_t argc = (size_t)(ins->b - 2);
				ce->u.call.args = (LuauExpr **)malloc(argc * sizeof(LuauExpr *));
				ce->u.call.argc = argc;
				for (size_t i = 0; i < argc; i++) {
					ce->u.call.args[i] = make_var(ctx, (uint8_t)(ins->a + 2 + i), pc);
				}
			}
		} else {
			ce = expr_new(LUAU_EXPR_CALL);
			ce->u.call.func = make_var(ctx, ins->a, pc);
			if (ins->b == 0) {
				ce->u.call.has_vararg = 1;
			} else if (ins->b > 1) {
				size_t argc = (size_t)(ins->b - 1);
				ce->u.call.args = (LuauExpr **)malloc(argc * sizeof(LuauExpr *));
				ce->u.call.argc = argc;
				for (size_t i = 0; i < argc; i++) {
					ce->u.call.args[i] = make_var(ctx, (uint8_t)(ins->a + 1 + i), pc);
				}
			}
		}
		/* Recognize tail/multi-return idiom: CALL A, B, 0; RETURN A, 0 -> return f(...) */
		if (ins->c == 0 && idx + 1 < end && ctx->insns[idx + 1].op == OP_RETURN && ctx->insns[idx + 1].a == ins->a &&
		    ctx->insns[idx + 1].b == 0) {
			mark_cov(ctx, idx, 1);
			mark_cov(ctx, idx + 1, 1);
			LuauStmt *s = stmt_new(LUAU_STMT_RETURN, pc, ctx->insns[idx + 1].pc + ctx->insns[idx + 1].size);
			s->u.ret.vals = (LuauExpr **)malloc(sizeof(LuauExpr *));
			s->u.ret.vals[0] = ce;
			s->u.ret.count = 1;
			sv_push(out, s);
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
			s->u.ret.vals = (LuauExpr **)malloc(nvals * sizeof(LuauExpr *));
			s->u.ret.count = nvals;
			for (size_t i = 0; i < nvals - 1; i++) {
				s->u.ret.vals[i] = make_var(ctx, (uint8_t)(rbase + i), pc);
			}
			s->u.ret.vals[nvals - 1] = ce;
			sv_push(out, s);
			return idx + 2;
		}
		if (ins->c == 1) {
			mark_cov(ctx, idx, 1);
			LuauStmt *s = stmt_new(LUAU_STMT_CALL, pc, pc_end);
			s->u.call.expr = ce;
			sv_push(out, s);
		} else if (ins->c == 2) {
			mark_cov(ctx, idx, 1);
			emit_local(out, ctx, ins->a, ce, pc, pc_end);
		} else if (ins->c > 2) {
			mark_cov(ctx, idx, 1);
			size_t nret = (size_t)(ins->c - 1);
			LuauStmt *s = stmt_new(LUAU_STMT_LOCAL, pc, pc_end);
			s->u.assign.lhs = (LuauExpr **)malloc(nret * sizeof(LuauExpr *));
			s->u.assign.lhs_count = nret;
			for (size_t i = 0; i < nret; i++) s->u.assign.lhs[i] = make_var(ctx, (uint8_t)(ins->a + i), pc);
			s->u.assign.rhs = (LuauExpr **)malloc(sizeof(LuauExpr *));
			s->u.assign.rhs[0] = ce;
			s->u.assign.rhs_count = 1;
			sv_push(out, s);
		} else {
			/* Open-top call whose result feeds a subsequent CALL(..., b=0),
			 * possibly separated by GETIMPORT/GETGLOBAL/MOVE setup (e.g. table.insert(t, f(...))). */
			int feeds_call = 0;
			for (size_t k = 1; k <= 3 && idx + k < end; k++) {
				uint8_t nok = ctx->insns[idx + k].op;
				if (nok == OP_CALL && ctx->insns[idx + k].b == 0) {
					feeds_call = 1;
					break;
				}
				if (nok == OP_RETURN && ctx->insns[idx + k].b == 0) {
					feeds_call = 1;
					break;
				}
				if (nok != OP_GETIMPORT && nok != OP_GETGLOBAL && nok != OP_MOVE && nok != OP_GETTABLEKS &&
				    nok != OP_FASTCALL && nok != OP_FASTCALL1 && nok != OP_FASTCALL2 && nok != OP_FASTCALL2K &&
				    nok != OP_FASTCALL3) {
					break;
				}
			}
			if (feeds_call) {
				mark_cov(ctx, idx, 1);
				emit_local(out, ctx, ins->a, ce, pc, pc_end);
			} else {
				mark_cov(ctx, idx, 2);
				record_reason(ctx->res, "CALL multi-return");
				emit_local(out, ctx, ins->a, ce, pc, pc_end);
				if (out->count > 0) out->items[out->count - 1]->note = xstrdup("CALL multi-return");
			}
		}
		return idx + 1;
	}

	case OP_RETURN: {
		LuauStmt *s = stmt_new(LUAU_STMT_RETURN, pc, pc_end);
		if (ins->b == 1) {
			mark_cov(ctx, idx, 1);
		} else if (ins->b == 0) {
			mark_cov(ctx, idx, 2);
			record_reason(ctx->res, "RETURN multi-value");
			s->u.ret.vals = (LuauExpr **)malloc(sizeof(LuauExpr *));
			s->u.ret.vals[0] = make_var(ctx, ins->a, pc);
			s->u.ret.count = 1;
			s->u.ret.multi_ret = 1;
			s->note = xstrdup("RETURN multi-value");
		} else {
			mark_cov(ctx, idx, 1);
			size_t n = (size_t)(ins->b - 1);
			s->u.ret.vals = (LuauExpr **)malloc(n * sizeof(LuauExpr *));
			s->u.ret.count = n;
			for (size_t i = 0; i < n; i++) s->u.ret.vals[i] = make_var(ctx, (uint8_t)(ins->a + i), pc);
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
		e->u.binop.op = op;
		e->u.binop.lhs = make_var(ctx, ins->b, pc);
		e->u.binop.rhs = make_var(ctx, ins->c, pc);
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
		e->u.binop.op = op;
		e->u.binop.lhs = make_var(ctx, ins->b, pc);
		e->u.binop.rhs = const_to_expr(ctx, ins->c, 0);
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_SUBRK:
	case OP_DIVRK: {
		LuauExpr *e = expr_new(LUAU_EXPR_BINOP);
		e->u.binop.op = (ins->op == OP_SUBRK) ? "-" : "/";
		e->u.binop.lhs = const_to_expr(ctx, ins->b, 0);
		e->u.binop.rhs = make_var(ctx, ins->c, pc);
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_CONCAT: {
		LuauExpr *e = expr_new(LUAU_EXPR_CONCAT);
		size_t n = ins->c >= ins->b ? (size_t)(ins->c - ins->b + 1) : 0;
		e->u.concat.count = n;
		if (n > 0) {
			e->u.concat.parts = (LuauExpr **)malloc(n * sizeof(LuauExpr *));
			for (size_t i = 0; i < n; i++) {
				e->u.concat.parts[i] = make_var(ctx, (uint8_t)(ins->b + i), pc);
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
		e->u.unop.op = (ins->op == OP_NOT) ? "not " : (ins->op == OP_MINUS ? "-" : "#");
		e->u.unop.arg = make_var(ctx, ins->b, pc);
		mark_cov(ctx, idx, 1);
		emit_local(out, ctx, ins->a, e, pc, pc_end);
		return idx + 1;
	}

	case OP_GETVARARGS: {
		if (ins->b == 2 || ins->b == 0) {
			mark_cov(ctx, idx, 1);
			emit_local(out, ctx, ins->a, expr_new(LUAU_EXPR_VARARG), pc, pc_end);
		} else if (ins->b > 2) {
			mark_cov(ctx, idx, 1);
			size_t nret = (size_t)(ins->b - 1);
			LuauStmt *s = stmt_new(LUAU_STMT_LOCAL, pc, pc_end);
			s->u.assign.lhs = (LuauExpr **)malloc(nret * sizeof(LuauExpr *));
			s->u.assign.lhs_count = nret;
			for (size_t i = 0; i < nret; i++) s->u.assign.lhs[i] = make_var(ctx, (uint8_t)(ins->a + i), pc);
			s->u.assign.rhs = (LuauExpr **)malloc(sizeof(LuauExpr *));
			s->u.assign.rhs[0] = expr_new(LUAU_EXPR_VARARG);
			s->u.assign.rhs_count = 1;
			sv_push(out, s);
		} else {
			mark_cov(ctx, idx, 1);
		}
		return idx + 1;
	}

	case OP_FORNPREP: {
		if (target_pc >= 0 && (uint32_t)target_pc < ctx->proto->sizecode) {
			int32_t end_idx = ctx->pc_to_idx[target_pc];
			if (end_idx > (int32_t)idx + 1 && (size_t)end_idx <= end) {
				mark_cov(ctx, idx, 1);
				char tmp[64];
				LuauStmt *s = stmt_new(LUAU_STMT_FOR_NUM, pc, (uint32_t)target_pc);
				s->u.for_num.var = xstrdup(get_reg_name(ctx, (uint8_t)(ins->a + 2), pc, tmp, sizeof(tmp)));
				s->u.for_num.init = make_var(ctx, (uint8_t)(ins->a + 2), pc);
				s->u.for_num.limit = make_var(ctx, ins->a, pc);
				s->u.for_num.step = make_var(ctx, (uint8_t)(ins->a + 1), pc);
				if (ctx->loop_depth < 32) {
					ctx->loops[ctx->loop_depth].start_pc = (int64_t)pc;
					ctx->loops[ctx->loop_depth].end_pc = target_pc;
					ctx->loop_depth++;
				}
				StmtVec body = {0};
				size_t limit_idx = (size_t)end_idx;
				if (limit_idx > idx + 1 && ctx->insns[limit_idx - 1].op == OP_FORNLOOP) {
					mark_cov(ctx, limit_idx - 1, 1);
					limit_idx--;
				}
				lift_range(ctx, idx + 1, limit_idx, &body);
				if (ctx->loop_depth > 0) ctx->loop_depth--;
				s->u.for_num.body = body.items;
				s->u.for_num.count = body.count;
				sv_push(out, s);
				return (size_t)end_idx;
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
		if (target_pc >= 0 && (uint32_t)target_pc < ctx->proto->sizecode) {
			int32_t end_idx = ctx->pc_to_idx[target_pc];
			if (end_idx > (int32_t)idx && (size_t)end_idx <= end) {
				mark_cov(ctx, idx, 1);
				char tmp[64];
				LuauStmt *s = stmt_new(LUAU_STMT_FOR_GEN, pc, (uint32_t)target_pc);
				s->u.for_gen.var_count = 2;
				s->u.for_gen.vars = (char **)malloc(2 * sizeof(char *));
				s->u.for_gen.vars[0] = xstrdup(get_reg_name(ctx, (uint8_t)(ins->a + 3), pc, tmp, sizeof(tmp)));
				s->u.for_gen.vars[1] = xstrdup(get_reg_name(ctx, (uint8_t)(ins->a + 4), pc, tmp, sizeof(tmp)));
				s->u.for_gen.iter = make_var(ctx, ins->a, pc);
				if (ctx->loop_depth < 32) {
					ctx->loops[ctx->loop_depth].start_pc = (int64_t)pc;
					ctx->loops[ctx->loop_depth].end_pc = target_pc;
					ctx->loop_depth++;
				}
				StmtVec body = {0};
				lift_range(ctx, idx + 1, (size_t)end_idx, &body);
				if (ctx->loop_depth > 0) ctx->loop_depth--;
				s->u.for_gen.body = body.items;
				s->u.for_gen.count = body.count;
				sv_push(out, s);
				size_t next_idx = (size_t)end_idx;
				if (next_idx < ctx->insn_count && ctx->insns[next_idx].op == OP_FORGLOOP) {
					mark_cov(ctx, next_idx, 1);
					next_idx++;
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

	case OP_JUMP:
	case OP_JUMPBACK:
	case OP_JUMPX: {
		if (ctx->loop_depth > 0) {
			LoopCtx lc = ctx->loops[ctx->loop_depth - 1];
			if (target_pc == lc.end_pc) {
				mark_cov(ctx, idx, 1);
				sv_push(out, stmt_new(LUAU_STMT_BREAK, pc, pc_end));
				return idx + 1;
			}
			if (target_pc == lc.start_pc) {
				mark_cov(ctx, idx, 1);
				sv_push(out, stmt_new(LUAU_STMT_CONTINUE, pc, pc_end));
				return idx + 1;
			}
		}
		char msg[96];
		const char *opn = ins->op < LUAU_OPCODE_COUNT ? LUAU_OPCODE_TABLE[ins->op].name : "JUMP";
		snprintf(msg, sizeof(msg), "unstructured %s to pc=%lld", opn, (long long)target_pc);
		emit_partial_msg(out, ctx, idx, ins->op == OP_JUMPBACK ? "unstructured JUMPBACK" : "unstructured JUMP", msg);
		return idx + 1;
	}

	default:
		break;
	}

	if (is_cond_jump(ins->op)) {
		/* Backward conditional jump -> emit guard/continue or repeat-until hint */
		if (ins->d < 0) {
			LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, pc_end);
			s->u.if_stmt.branch_count = 1;
			s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
			s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 1);
			s->u.if_stmt.branches[0].body = (LuauStmt **)malloc(sizeof(LuauStmt *));
			s->u.if_stmt.branches[0].body[0] = stmt_new(LUAU_STMT_CONTINUE, pc, pc_end);
			s->u.if_stmt.branches[0].count = 1;
			char note[64];
			snprintf(note, sizeof(note), "backward jump to pc=%lld", (long long)target_pc);
			s->note = xstrdup(note);
			mark_cov(ctx, idx, 2);
			record_reason(ctx->res, "backward conditional jump");
			sv_push(out, s);
			return idx + 1;
		}
		/* Loop exit guard -> if <cond> then break end */
		if (ctx->loop_depth > 0 && target_pc == ctx->loops[ctx->loop_depth - 1].end_pc) {
			mark_cov(ctx, idx, 1);
			LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, pc_end);
			s->u.if_stmt.branch_count = 1;
			s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
			s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 1);
			s->u.if_stmt.branches[0].body = (LuauStmt **)malloc(sizeof(LuauStmt *));
			s->u.if_stmt.branches[0].body[0] = stmt_new(LUAU_STMT_BREAK, pc, pc_end);
			s->u.if_stmt.branches[0].count = 1;
			sv_push(out, s);
			return idx + 1;
		}
		/* Detect structured while loop:
		 *   cond_jump -> target_pc (loop exit)
		 *   ...body...
		 *   JUMPBACK -> ins->pc (right before target_pc)
		 */
		if (target_pc >= 0 && (uint32_t)target_pc < ctx->proto->sizecode) {
			int32_t t_idx = ctx->pc_to_idx[target_pc];
			if (t_idx > (int32_t)idx + 1 && (size_t)t_idx <= end && (t_idx - (int32_t)idx) <= 512) {
				const LuauInsn *last = &ctx->insns[t_idx - 1];
				if (last->op == OP_JUMPBACK && luau_insn_target_pc(last) == (int64_t)pc) {
					mark_cov(ctx, idx, 1);
					mark_cov(ctx, (size_t)t_idx - 1, 1);
					LuauStmt *s = stmt_new(LUAU_STMT_WHILE, pc, (uint32_t)target_pc);
					s->u.loop.cond = build_cond(ctx, ins, 0);
					if (ctx->loop_depth < 32) {
						ctx->loops[ctx->loop_depth].start_pc = (int64_t)pc;
						ctx->loops[ctx->loop_depth].end_pc = target_pc;
						ctx->loop_depth++;
					}
					StmtVec body = {0};
					lift_range(ctx, idx + 1, (size_t)t_idx - 1, &body);
					if (ctx->loop_depth > 0) ctx->loop_depth--;
					s->u.loop.body = body.items;
					s->u.loop.count = body.count;
					sv_push(out, s);
					return (size_t)t_idx;
				}
				/* Structured if / elseif / else */
				mark_cov(ctx, idx, 1);
				LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, (uint32_t)target_pc);
				s->u.if_stmt.branch_count = 1;
				s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
				s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 0);
				size_t then_end = (size_t)t_idx;
				size_t else_end = 0;
				const LuauInsn *tj = &ctx->insns[t_idx - 1];
				if (tj->op == OP_JUMP || tj->op == OP_JUMPX) {
					int64_t jt = luau_insn_target_pc(tj);
					if (jt >= 0 && (uint32_t)jt < ctx->proto->sizecode) {
						int32_t eidx = ctx->pc_to_idx[jt];
						if (eidx > t_idx && (size_t)eidx <= end && (eidx - t_idx) <= 512) {
							mark_cov(ctx, (size_t)t_idx - 1, 1);
							then_end = (size_t)t_idx - 1;
							else_end = (size_t)eidx;
						}
					}
				}
				StmtVec then_body = {0};
				lift_range(ctx, idx + 1, then_end, &then_body);
				s->u.if_stmt.branches[0].body = then_body.items;
				s->u.if_stmt.branches[0].count = then_body.count;
				if (else_end > (size_t)t_idx) {
					StmtVec else_body = {0};
					lift_range(ctx, (size_t)t_idx, else_end, &else_body);
					/* Flatten single-statement else { if ... end } into elseif */
					if (else_body.count == 1 && else_body.items[0]->kind == LUAU_STMT_IF) {
						LuauStmt *inner = else_body.items[0];
						size_t nb = 1 + inner->u.if_stmt.branch_count;
						LuauIfBranch *merged = (LuauIfBranch *)realloc(s->u.if_stmt.branches,
						                                               nb * sizeof(LuauIfBranch));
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
					} else {
						s->u.if_stmt.else_body = else_body.items;
						s->u.if_stmt.else_count = else_body.count;
					}
					sv_push(out, s);
					return else_end;
				}
				sv_push(out, s);
				return (size_t)t_idx;
			}
		}
		/* Unstructured conditional jump fallback */
		LuauStmt *s = stmt_new(LUAU_STMT_IF, pc, pc_end);
		s->u.if_stmt.branch_count = 1;
		s->u.if_stmt.branches = (LuauIfBranch *)calloc(1, sizeof(LuauIfBranch));
		s->u.if_stmt.branches[0].cond = build_cond(ctx, ins, 1);
		char note[96], reason[64];
		snprintf(note, sizeof(note), "unstructured jump to pc=%lld", (long long)target_pc);
		snprintf(reason, sizeof(reason), "unstructured %s",
		         ins->op < LUAU_OPCODE_COUNT ? LUAU_OPCODE_TABLE[ins->op].name : "CONDJUMP");
		s->note = xstrdup(note);
		mark_cov(ctx, idx, 2);
		record_reason(ctx->res, reason);
		sv_push(out, s);
		return idx + 1;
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

static LuauProtoLift *lift_proto(const LuauBytecode *bc, uint32_t pid, LuauLiftResult *res, int depth) {
	if (pid >= bc->proto_count) return NULL;
	const LuauProto *p = &bc->protos[pid];

	LifterCtx *ctx_p = (LifterCtx *)calloc(1, sizeof(LifterCtx));
	if (!ctx_p) return NULL;
	LifterCtx *ctx = ctx_p;
	ctx->bc = bc;
	ctx->proto = p;
	ctx->res = res;
	ctx->depth = depth;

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
			for (uint8_t i = 0; i < p->numparams; i++) {
				pl->params[i] = xstrdup(ctx->reg_name[i]);
			}
		}
		pl->upval_count = p->nupvalnames;
		if (p->nupvalnames > 0) {
			pl->upval_names = (char **)calloc(p->nupvalnames, sizeof(char *));
			for (uint32_t i = 0; i < p->nupvalnames; i++) {
				char tmp[64];
				pl->upval_names[i] = xstrdup(get_upval_name(ctx, (uint8_t)i, tmp, sizeof(tmp)));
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
	if (!bc || bc->proto_count == 0) {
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

	out->main_proto = lift_proto(bc, bc->mainid, out, 0);
	if (!out->main_proto) {
		snprintf(out->error, sizeof(out->error), "failed to lift main proto %u", bc->mainid);
		return -1;
	}
	return 0;
}
