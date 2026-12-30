#include "luau_print.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void luau_sb_init(LuauStrBuf *sb) {
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
	sb->oom = 0;
}

void luau_sb_free(LuauStrBuf *sb) {
	if (!sb) return;
	free(sb->data);
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
	sb->oom = 0;
}

static int sb_reserve(LuauStrBuf *sb, size_t extra) {
	if (sb->oom) return 0;
	if (extra >= SIZE_MAX - sb->len) {
		sb->oom = 1;
		return 0;
	}
	size_t need = sb->len + extra + 1;
	if (need <= sb->cap) return 1;
	size_t ncap = sb->cap ? sb->cap : 512;
	while (ncap < need) {
		if (ncap > SIZE_MAX / 2) {
			ncap = need;
			break;
		}
		ncap *= 2;
	}
	char *nd = (char *)realloc(sb->data, ncap);
	if (!nd) {
		sb->oom = 1;
		return 0;
	}
	sb->data = nd;
	sb->cap = ncap;
	return 1;
}

void luau_sb_append_len(LuauStrBuf *sb, const char *s, size_t n) {
	if (n == 0) {
		if (sb_reserve(sb, 0)) sb->data[sb->len] = '\0';
		return;
	}
	if (!sb_reserve(sb, n)) return;
	memcpy(sb->data + sb->len, s, n);
	sb->len += n;
	sb->data[sb->len] = '\0';
}

void luau_sb_append(LuauStrBuf *sb, const char *s) {
	if (!s) return;
	luau_sb_append_len(sb, s, strlen(s));
}

void luau_sb_printf(LuauStrBuf *sb, const char *fmt, ...) {
	va_list ap, ap2;
	va_start(ap, fmt);
	va_copy(ap2, ap);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n < 0 || !sb_reserve(sb, (size_t)n)) {
		va_end(ap2);
		return;
	}
	int n2 = vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap2);
	va_end(ap2);
	if (n2 < 0) {
		sb->data[sb->len] = '\0';
		return;
	}
	sb->len += (size_t)n2 <= (size_t)n ? (size_t)n2 : (size_t)n;
}

void luau_sb_append_lua_str(LuauStrBuf *sb, const char *s) {
	if (!s) s = "";
	luau_sb_append_len(sb, "\"", 1);
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = *p;
		if (c == '\\')
			luau_sb_append_len(sb, "\\\\", 2);
		else if (c == '"')
			luau_sb_append_len(sb, "\\\"", 2);
		else if (c == '\a')
			luau_sb_append_len(sb, "\\a", 2);
		else if (c == '\b')
			luau_sb_append_len(sb, "\\b", 2);
		else if (c == '\f')
			luau_sb_append_len(sb, "\\f", 2);
		else if (c == '\v')
			luau_sb_append_len(sb, "\\v", 2);
		else if (c == '\n')
			luau_sb_append_len(sb, "\\n", 2);
		else if (c == '\r')
			luau_sb_append_len(sb, "\\r", 2);
		else if (c == '\t')
			luau_sb_append_len(sb, "\\t", 2);
		else if (c >= 32 && c < 127)
			luau_sb_append_len(sb, (const char *)p, 1);
		else
			luau_sb_printf(sb, "\\x%02x", c);
	}
	luau_sb_append_len(sb, "\"", 1);
}

void luau_sb_append_json_str(LuauStrBuf *sb, const char *s) {
	if (!s) s = "";
	luau_sb_append_len(sb, "\"", 1);
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = *p;
		if (c == '\\')
			luau_sb_append_len(sb, "\\\\", 2);
		else if (c == '"')
			luau_sb_append_len(sb, "\\\"", 2);
		else if (c == '\a')
			luau_sb_append_len(sb, "\\a", 2);
		else if (c == '\b')
			luau_sb_append_len(sb, "\\b", 2);
		else if (c == '\f')
			luau_sb_append_len(sb, "\\f", 2);
		else if (c == '\v')
			luau_sb_append_len(sb, "\\v", 2);
		else if (c == '\n')
			luau_sb_append_len(sb, "\\n", 2);
		else if (c == '\r')
			luau_sb_append_len(sb, "\\r", 2);
		else if (c == '\t')
			luau_sb_append_len(sb, "\\t", 2);
		else if (c < 0x20)
			luau_sb_printf(sb, "\\u%04x", c);
		else
			luau_sb_append_len(sb, (const char *)p, 1);
	}
	luau_sb_append_len(sb, "\"", 1);
}

static void sb_indent(LuauStrBuf *sb, int depth) {
	for (int i = 0; i < depth; i++) luau_sb_append_len(sb, "\t", 1);
}

static void print_expr(const LuauExpr *e, int depth, LuauStrBuf *sb);
static void print_stmt_list(LuauStmt *const *list, size_t count, int depth, LuauStrBuf *sb);

static int expr_needs_postfix_parens(const LuauExpr *e) {
	if (!e) return 0;
	switch (e->kind) {
	case LUAU_EXPR_VAR:
	case LUAU_EXPR_UPVAL:
	case LUAU_EXPR_GLOBAL:
	case LUAU_EXPR_IMPORT:
	case LUAU_EXPR_FIELD:
	case LUAU_EXPR_INDEX:
	case LUAU_EXPR_CALL:
	case LUAU_EXPR_NAMECALL:
	case LUAU_EXPR_RAW:
		return 0;
	default:
		return 1;
	}
}

static int binop_prec(const char *op, int *right_assoc) {
	*right_assoc = 0;
	if (!op) return 0;
	if (strcmp(op, "or") == 0) return 1;
	if (strcmp(op, "and") == 0) return 2;
	if (strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 || strcmp(op, ">") == 0 || strcmp(op, ">=") == 0 ||
	    strcmp(op, "==") == 0 || strcmp(op, "~=") == 0) {
		return 3;
	}
	if (strcmp(op, "..") == 0) {
		*right_assoc = 1;
		return 4;
	}
	if (strcmp(op, "+") == 0 || strcmp(op, "-") == 0) return 5;
	if (strcmp(op, "*") == 0 || strcmp(op, "/") == 0 || strcmp(op, "//") == 0 || strcmp(op, "%") == 0) return 6;
	if (strcmp(op, "^") == 0) {
		*right_assoc = 1;
		return 8;
	}
	return 0;
}

static void print_expr_postfix_base(const LuauExpr *e, int depth, LuauStrBuf *sb) {
	if (expr_needs_postfix_parens(e)) {
		luau_sb_append_len(sb, "(", 1);
		print_expr(e, depth, sb);
		luau_sb_append_len(sb, ")", 1);
	} else {
		print_expr(e, depth, sb);
	}
}

static void print_expr(const LuauExpr *e, int depth, LuauStrBuf *sb) {
	if (!e) {
		luau_sb_append(sb, "nil");
		return;
	}
	switch (e->kind) {
	case LUAU_EXPR_NIL:
		luau_sb_append(sb, "nil");
		break;
	case LUAU_EXPR_BOOL:
		luau_sb_append(sb, e->u.b ? "true" : "false");
		break;
	case LUAU_EXPR_INT:
		luau_sb_printf(sb, "%lld", (long long)e->u.iv);
		break;
	case LUAU_EXPR_NUM: {
		char buf[64];
		luau_format_num(e->u.num, buf, sizeof(buf));
		luau_sb_append(sb, buf);
		break;
	}
	case LUAU_EXPR_STR:
		luau_sb_append_lua_str(sb, e->u.str);
		break;
	case LUAU_EXPR_VAR:
	case LUAU_EXPR_UPVAL:
	case LUAU_EXPR_GLOBAL:
	case LUAU_EXPR_IMPORT:
	case LUAU_EXPR_RAW:
		luau_sb_append(sb, e->u.str ? e->u.str : "");
		break;
	case LUAU_EXPR_VARARG:
		luau_sb_append(sb, "...");
		break;
	case LUAU_EXPR_VEC: {
		char x[32], y[32], z[32];
		luau_format_num(e->u.vec[0], x, sizeof(x));
		luau_format_num(e->u.vec[1], y, sizeof(y));
		luau_format_num(e->u.vec[2], z, sizeof(z));
		luau_sb_printf(sb, "vector.create(%s, %s, %s)", x, y, z);
		break;
	}
	case LUAU_EXPR_TABLE:
		if (e->u.table.count == 0) {
			luau_sb_append(sb, "{}");
		} else {
			luau_sb_append(sb, "{");
			for (size_t i = 0; i < e->u.table.count; i++) {
				if (i > 0) luau_sb_append(sb, ", ");
				const LuauTableEntry *te = &e->u.table.entries[i];
				if (te->key) {
					if (te->key->kind == LUAU_EXPR_STR && luau_is_valid_ident(te->key->u.str)) {
						luau_sb_append(sb, te->key->u.str);
						luau_sb_append(sb, " = ");
					} else {
						luau_sb_append(sb, "[");
						print_expr(te->key, depth, sb);
						luau_sb_append(sb, "] = ");
					}
				}
				print_expr(te->val, depth, sb);
			}
			luau_sb_append(sb, "}");
		}
		break;
	case LUAU_EXPR_FIELD:
		print_expr_postfix_base(e->u.field.obj, depth, sb);
		if (e->u.field.field && luau_is_valid_ident(e->u.field.field)) {
			luau_sb_append(sb, ".");
			luau_sb_append(sb, e->u.field.field);
		} else {
			luau_sb_append(sb, "[");
			luau_sb_append_lua_str(sb, e->u.field.field ? e->u.field.field : "");
			luau_sb_append(sb, "]");
		}
		break;
	case LUAU_EXPR_INDEX:
		print_expr_postfix_base(e->u.index.obj, depth, sb);
		luau_sb_append(sb, "[");
		print_expr(e->u.index.key, depth, sb);
		luau_sb_append(sb, "]");
		break;
	case LUAU_EXPR_BINOP: {
		const char *op = e->u.binop.op ? e->u.binop.op : "?";
		int ra = 0;
		int prec = binop_prec(op, &ra);
		int l_paren = 0, r_paren = 0;
		if (e->u.binop.lhs && e->u.binop.lhs->kind == LUAU_EXPR_BINOP) {
			int lra = 0;
			int lp = binop_prec(e->u.binop.lhs->u.binop.op, &lra);
			if (prec > 0 && lp > 0 && (lp < prec || (lp == prec && ra))) l_paren = 1;
		} else if (e->u.binop.lhs && e->u.binop.lhs->kind == LUAU_EXPR_UNOP && strcmp(op, "^") == 0) {
			l_paren = 1;
		}
		if (e->u.binop.rhs && e->u.binop.rhs->kind == LUAU_EXPR_BINOP) {
			int rra = 0;
			int rp = binop_prec(e->u.binop.rhs->u.binop.op, &rra);
			if (prec > 0 && rp > 0 && (rp < prec || (rp == prec && !ra))) r_paren = 1;
		}
		if (l_paren) luau_sb_append_len(sb, "(", 1);
		print_expr(e->u.binop.lhs, depth, sb);
		if (l_paren) luau_sb_append_len(sb, ")", 1);
		luau_sb_printf(sb, " %s ", op);
		if (r_paren) luau_sb_append_len(sb, "(", 1);
		print_expr(e->u.binop.rhs, depth, sb);
		if (r_paren) luau_sb_append_len(sb, ")", 1);
		break;
	}
	case LUAU_EXPR_UNOP: {
		const char *op = e->u.unop.op ? e->u.unop.op : "";
		int is_minus = strcmp(op, "-") == 0;
		int is_not = strcmp(op, "not") == 0 || strcmp(op, "not ") == 0;
		int arg_parens = 0;
		if (e->u.unop.arg) {
			if (e->u.unop.arg->kind == LUAU_EXPR_BINOP || e->u.unop.arg->kind == LUAU_EXPR_CONCAT) {
				arg_parens = 1;
			} else if (is_minus && e->u.unop.arg->kind == LUAU_EXPR_UNOP && e->u.unop.arg->u.unop.op &&
			           e->u.unop.arg->u.unop.op[0] == '-') {
				arg_parens = 1;
			}
		}
		luau_sb_append(sb, is_not ? "not " : op);
		if (arg_parens) luau_sb_append_len(sb, "(", 1);
		print_expr(e->u.unop.arg, depth, sb);
		if (arg_parens) luau_sb_append_len(sb, ")", 1);
		break;
	}
	case LUAU_EXPR_CONCAT:
		for (size_t i = 0; i < e->u.concat.count; i++) {
			if (i > 0) luau_sb_append(sb, " .. ");
			const LuauExpr *part = e->u.concat.parts[i];
			int need_p = 0;
			if (part && part->kind == LUAU_EXPR_BINOP) {
				int pra = 0;
				int pp = binop_prec(part->u.binop.op, &pra);
				if (pp > 0 && pp < 4) need_p = 1;
			} else if (part && part->kind == LUAU_EXPR_UNOP && part->u.unop.op &&
			           (strcmp(part->u.unop.op, "not") == 0 || strcmp(part->u.unop.op, "not ") == 0)) {
				need_p = 1;
			}
			if (need_p) luau_sb_append_len(sb, "(", 1);
			print_expr(part, depth, sb);
			if (need_p) luau_sb_append_len(sb, ")", 1);
		}
		break;
	case LUAU_EXPR_CALL:
	case LUAU_EXPR_NAMECALL:
		print_expr_postfix_base(e->u.call.func, depth, sb);
		if (e->kind == LUAU_EXPR_NAMECALL && e->u.call.method) {
			luau_sb_append(sb, ":");
			luau_sb_append(sb, e->u.call.method);
		}
		luau_sb_append(sb, "(");
		if (e->u.call.has_vararg) {
			luau_sb_append(sb, "...");
		} else {
			for (size_t i = 0; i < e->u.call.argc; i++) {
				if (i > 0) luau_sb_append(sb, ", ");
				print_expr(e->u.call.args[i], depth, sb);
			}
		}
		luau_sb_append(sb, ")");
		break;
	case LUAU_EXPR_CLOSURE: {
		const LuauProtoLift *pl = e->u.closure.proto;
		luau_sb_append(sb, "function(");
		if (pl) {
			for (size_t i = 0; i < pl->param_count; i++) {
				if (i > 0) luau_sb_append(sb, ", ");
				luau_sb_append(sb, pl->params[i] ? pl->params[i] : "_");
			}
			if (pl->is_vararg) {
				if (pl->param_count > 0) luau_sb_append(sb, ", ");
				luau_sb_append(sb, "...");
			}
		}
		luau_sb_append(sb, ")");
		if (!pl || pl->body_count == 0) {
			luau_sb_append(sb, " end");
		} else {
			luau_sb_append(sb, "\n");
			print_stmt_list(pl->body, pl->body_count, depth + 1, sb);
			sb_indent(sb, depth);
			luau_sb_append(sb, "end");
		}
		break;
	}
	}
}

static void print_stmt(const LuauStmt *s, int depth, LuauStrBuf *sb) {
	if (!s) return;
	switch (s->kind) {
	case LUAU_STMT_BLOCK:
		print_stmt_list(s->u.block.stmts, s->u.block.count, depth, sb);
		break;
	case LUAU_STMT_LOCAL:
		sb_indent(sb, depth);
		luau_sb_append(sb, "local ");
		for (size_t i = 0; i < s->u.assign.lhs_count; i++) {
			if (i > 0) luau_sb_append(sb, ", ");
			print_expr(s->u.assign.lhs[i], depth, sb);
		}
		if (s->u.assign.rhs_count > 0) {
			luau_sb_append(sb, " = ");
			for (size_t i = 0; i < s->u.assign.rhs_count; i++) {
				if (i > 0) luau_sb_append(sb, ", ");
				print_expr(s->u.assign.rhs[i], depth, sb);
			}
		}
		if (s->note) luau_sb_printf(sb, " -- LIFT PARTIAL: %s", s->note);
		luau_sb_append(sb, "\n");
		break;
	case LUAU_STMT_ASSIGN:
		sb_indent(sb, depth);
		for (size_t i = 0; i < s->u.assign.lhs_count; i++) {
			if (i > 0) luau_sb_append(sb, ", ");
			print_expr(s->u.assign.lhs[i], depth, sb);
		}
		luau_sb_append(sb, " = ");
		if (s->u.assign.rhs_count == 0) {
			luau_sb_append(sb, "nil");
		} else {
			for (size_t i = 0; i < s->u.assign.rhs_count; i++) {
				if (i > 0) luau_sb_append(sb, ", ");
				print_expr(s->u.assign.rhs[i], depth, sb);
			}
		}
		if (s->note) luau_sb_printf(sb, " -- LIFT PARTIAL: %s", s->note);
		luau_sb_append(sb, "\n");
		break;
	case LUAU_STMT_CALL:
		sb_indent(sb, depth);
		print_expr(s->u.call.expr, depth, sb);
		if (s->note) luau_sb_printf(sb, " -- LIFT PARTIAL: %s", s->note);
		luau_sb_append(sb, "\n");
		break;
	case LUAU_STMT_RETURN:
		sb_indent(sb, depth);
		luau_sb_append(sb, "return");
		if (s->u.ret.count > 0) {
			luau_sb_append(sb, " ");
			for (size_t i = 0; i < s->u.ret.count; i++) {
				if (i > 0) luau_sb_append(sb, ", ");
				print_expr(s->u.ret.vals[i], depth, sb);
			}
		}
		if (s->note) luau_sb_printf(sb, " -- LIFT PARTIAL: %s", s->note);
		luau_sb_append(sb, "\n");
		break;
	case LUAU_STMT_IF:
		if (s->u.if_stmt.branch_count == 0) {
			if (s->u.if_stmt.else_count > 0) {
				print_stmt_list(s->u.if_stmt.else_body, s->u.if_stmt.else_count, depth, sb);
			}
			break;
		}
		for (size_t b = 0; b < s->u.if_stmt.branch_count; b++) {
			sb_indent(sb, depth);
			luau_sb_append(sb, b == 0 ? "if " : "elseif ");
			print_expr(s->u.if_stmt.branches[b].cond, depth, sb);
			luau_sb_append(sb, " then");
			if (b == 0 && s->note) luau_sb_printf(sb, " -- LIFT PARTIAL: %s", s->note);
			luau_sb_append(sb, "\n");
			print_stmt_list(s->u.if_stmt.branches[b].body, s->u.if_stmt.branches[b].count, depth + 1, sb);
		}
		if (s->u.if_stmt.else_count > 0) {
			sb_indent(sb, depth);
			luau_sb_append(sb, "else\n");
			print_stmt_list(s->u.if_stmt.else_body, s->u.if_stmt.else_count, depth + 1, sb);
		}
		sb_indent(sb, depth);
		luau_sb_append(sb, "end\n");
		break;
	case LUAU_STMT_WHILE:
		sb_indent(sb, depth);
		luau_sb_append(sb, "while ");
		print_expr(s->u.loop.cond, depth, sb);
		luau_sb_append(sb, " do\n");
		print_stmt_list(s->u.loop.body, s->u.loop.count, depth + 1, sb);
		sb_indent(sb, depth);
		luau_sb_append(sb, "end\n");
		break;
	case LUAU_STMT_REPEAT:
		sb_indent(sb, depth);
		luau_sb_append(sb, "repeat\n");
		print_stmt_list(s->u.loop.body, s->u.loop.count, depth + 1, sb);
		sb_indent(sb, depth);
		luau_sb_append(sb, "until ");
		print_expr(s->u.loop.cond, depth, sb);
		luau_sb_append(sb, "\n");
		break;
	case LUAU_STMT_FOR_NUM:
		sb_indent(sb, depth);
		luau_sb_printf(sb, "for %s = ", s->u.for_num.var ? s->u.for_num.var : "i");
		print_expr(s->u.for_num.init, depth, sb);
		luau_sb_append(sb, ", ");
		print_expr(s->u.for_num.limit, depth, sb);
		if (s->u.for_num.step) {
			luau_sb_append(sb, ", ");
			print_expr(s->u.for_num.step, depth, sb);
		}
		luau_sb_append(sb, " do\n");
		print_stmt_list(s->u.for_num.body, s->u.for_num.count, depth + 1, sb);
		sb_indent(sb, depth);
		luau_sb_append(sb, "end\n");
		break;
	case LUAU_STMT_FOR_GEN:
		sb_indent(sb, depth);
		luau_sb_append(sb, "for ");
		for (size_t i = 0; i < s->u.for_gen.var_count; i++) {
			if (i > 0) luau_sb_append(sb, ", ");
			luau_sb_append(sb, s->u.for_gen.vars[i] ? s->u.for_gen.vars[i] : "_");
		}
		luau_sb_append(sb, " in ");
		print_expr(s->u.for_gen.iter, depth, sb);
		luau_sb_append(sb, " do\n");
		print_stmt_list(s->u.for_gen.body, s->u.for_gen.count, depth + 1, sb);
		sb_indent(sb, depth);
		luau_sb_append(sb, "end\n");
		break;
	case LUAU_STMT_BREAK:
		sb_indent(sb, depth);
		luau_sb_append(sb, "break\n");
		break;
	case LUAU_STMT_CONTINUE:
		sb_indent(sb, depth);
		luau_sb_append(sb, "continue\n");
		break;
	case LUAU_STMT_PARTIAL:
		sb_indent(sb, depth);
		luau_sb_printf(sb, "-- LIFT PARTIAL: %s\n", s->u.msg.text ? s->u.msg.text : "unknown");
		break;
	case LUAU_STMT_COMMENT:
		sb_indent(sb, depth);
		luau_sb_printf(sb, "-- %s\n", s->u.msg.text ? s->u.msg.text : "");
		break;
	}
}

static void print_stmt_list(LuauStmt *const *list, size_t count, int depth, LuauStrBuf *sb) {
	if (!list) return;
	for (size_t i = 0; i < count; i++) print_stmt(list[i], depth, sb);
}

void luau_print_source(const LuauLiftResult *res, int include_header, LuauStrBuf *out) {
	if (!res || !res->main_proto) {
		luau_sb_printf(out, "-- NOT RECOVERED: %s\n", res && res->error[0] ? res->error : "no AST");
		return;
	}
	if (include_header) {
		double cov_pct = res->total_insns > 0
		                     ? (100.0 * (double)(res->covered_insns + res->partial_insns) / (double)res->total_insns)
		                     : 100.0;
		const char *mode = res->opcode_mode == LUAU_OPCODE_MODE_MUL227 ? "mul227" : "standard";
		luau_sb_printf(out,
		               "-- Luau bytecode v%u/t%u | opcode_mode=%s | protos=%u | "
		               "bytes=%zu/%zu | coverage=%.1f%% (%zu/%zu, partial=%zu, uncovered=%zu) | lift=%s\n",
		               res->version, res->types_version, mode, res->proto_count, res->bytes_consumed, res->bytes_total,
		               cov_pct, res->covered_insns, res->total_insns, res->partial_insns, res->uncovered_insns,
		               res->is_partial ? "partial" : "full");
		if (res->reason_count > 0) {
			luau_sb_append(out, "-- Lift partial reasons: ");
			for (size_t i = 0; i < res->reason_count && i < 8; i++) {
				if (i > 0) luau_sb_append(out, ", ");
				luau_sb_printf(out, "%s (%u)", res->reasons[i].reason, res->reasons[i].count);
			}
			luau_sb_append(out, "\n");
		}
		luau_sb_append(out, "\n");
	}
	print_stmt_list(res->main_proto->body, res->main_proto->body_count, 0, out);
}

void luau_print_stats_json(const LuauLiftResult *res, LuauStrBuf *out) {
	if (!res) {
		luau_sb_append(out, "{\"error\":\"null result\"}");
		return;
	}
	double cov_pct = res->total_insns > 0 ? (100.0 * (double)res->covered_insns / (double)res->total_insns) : 100.0;
	const char *mode = res->opcode_mode == LUAU_OPCODE_MODE_MUL227 ? "mul227" : "standard";
	luau_sb_printf(out,
	               "{\"version\":%u,\"types_version\":%u,\"opcode_mode\":\"%s\","
	               "\"proto_count\":%u,\"mainid\":%u,"
	               "\"bytes_consumed\":%zu,\"bytes_total\":%zu,"
	               "\"total_insns\":%zu,\"covered_insns\":%zu,"
	               "\"partial_insns\":%zu,\"uncovered_insns\":%zu,"
	               "\"coverage_pct\":%.2f,\"lift_status\":\"%s\",\"reasons\":[",
	               res->version, res->types_version, mode, res->proto_count, res->mainid, res->bytes_consumed,
	               res->bytes_total, res->total_insns, res->covered_insns, res->partial_insns, res->uncovered_insns,
	               cov_pct, res->is_partial ? "partial" : "full");
	for (size_t i = 0; i < res->reason_count; i++) {
		if (i > 0) luau_sb_append(out, ",");
		luau_sb_append(out, "{\"reason\":");
		luau_sb_append_json_str(out, res->reasons[i].reason);
		luau_sb_printf(out, ",\"count\":%u}", res->reasons[i].count);
	}
	luau_sb_append(out, "]}");
}

void luau_print_proto_dump_json(const LuauBytecode *bc, LuauStrBuf *out) {
	if (!bc) {
		luau_sb_append(out, "[]");
		return;
	}
	luau_sb_append(out, "[");
	for (uint32_t i = 0; i < bc->proto_count; i++) {
		const LuauProto *p = &bc->protos[i];
		if (i > 0) luau_sb_append(out, ",");
		luau_sb_printf(out, "{\"id\":%u,\"name\":", p->id);
		luau_sb_append_json_str(out, luau_bc_string(bc, p->debugname_idx));
		luau_sb_printf(out,
		               ",\"numparams\":%u,\"nups\":%u,\"maxstack\":%u,"
		               "\"is_vararg\":%u,\"sizecode\":%u,\"sizek\":%u,"
		               "\"sizep\":%u,\"linedefined\":%u,\"consts\":[",
		               p->numparams, p->nups, p->maxstack, p->is_vararg, p->sizecode, p->sizek, p->sizep,
		               p->linedefined);
		for (uint32_t k = 0; k < p->sizek; k++) {
			if (k > 0) luau_sb_append(out, ",");
			luau_sb_printf(out, "%u", p->consts[k].tag);
		}
		luau_sb_append(out, "]}");
	}
	luau_sb_append(out, "]");
}

void luau_print_full_json(const LuauBytecode *bc, const LuauLiftResult *res, int include_protos, LuauStrBuf *out) {
	LuauStrBuf src;
	luau_sb_init(&src);
	luau_print_source(res, 1, &src);

	luau_sb_append(out, "{\"source\":");
	luau_sb_append_json_str(out, src.data ? src.data : "");
	luau_sb_append(out, ",\"stats\":");
	luau_print_stats_json(res, out);
	if (include_protos && bc) {
		luau_sb_append(out, ",\"protos\":");
		luau_print_proto_dump_json(bc, out);
	}
	luau_sb_append(out, "}");
	luau_sb_free(&src);
}
