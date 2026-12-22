/*
 * tests/test_hw_ops_test.c - Unit tests for pure C11 hw_diagnose_error, hw_build,
 * hw_test, hw_test_list, and hw_test_suite MCP tools.
 */
#include "test.h"

#include "mcp/hw_ops_test.h"

#include <string.h>

static int g_reg_count = 0;

static int count_schema_cb(const char *schema_json, void *ud) {
	(void)ud;
	if (!schema_json || !strstr(schema_json, "\"name\":\"hw_")) return -1;
	g_reg_count++;
	return 0;
}

static void test_register(void) {
	g_reg_count = 0;
	CHECK_EQ(hw_ops_test_register(count_schema_cb, NULL), 0);
	CHECK_EQ(g_reg_count, 5);
	size_t n = 0;
	const char *const *schemas = hw_ops_test_schemas(&n);
	CHECK(schemas != NULL, "schemas non-null");
	CHECK_EQ((int)n, 5);
}

static void test_diagnose_error(void) {
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	const char *args =
	    "{\"output\":\"src/foo.c:12:5: error: undeclared identifier 'bar'\\nsrc/foo.c:18:1: warning: unused variable\\n\"}";
	CHECK_EQ(hw_ops_diagnose_error(args, &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"category\":\"compile\"") != NULL, "detects compile category");
	CHECK(strstr((const char *)out.data, "\"errorCount\":1") != NULL, "counts 1 error");
	CHECK(strstr((const char *)out.data, "\"warningCount\":1") != NULL, "counts 1 warning");
	CHECK(strstr((const char *)out.data, "\"tool\":\"cc\"") != NULL, "tags cc tool");

	// Missing output returns clear error.
	hw_buf_clear(&out);
	CHECK(hw_ops_diagnose_error("{}", &out, &is_err) != 0, "missing output fails");
	CHECK_EQ(is_err, 1);

	// TSC error.
	hw_buf_clear(&out);
	const char *tsc_args =
	    "{\"output\":\"src/app.ts(10,3): error TS2322: Type 'string' is not assignable to 'number'.\"}";
	CHECK_EQ(hw_ops_diagnose_error(tsc_args, &out, &is_err), 0);
	CHECK(strstr((const char *)out.data, "\"category\":\"typecheck\"") != NULL, "detects tsc category");
	CHECK(strstr((const char *)out.data, "\"code\":\"TS2322\"") != NULL, "extracts TS2322");

	// Cargo error.
	hw_buf_clear(&out);
	const char *rs_args = "{\"output\":\"error[E0308]: mismatched types\\n --> src/main.rs:7:12\\n\"}";
	CHECK_EQ(hw_ops_diagnose_error(rs_args, &out, &is_err), 0);
	CHECK(strstr((const char *)out.data, "\"tool\":\"cargo\"") != NULL, "detects cargo tool");
	CHECK(strstr((const char *)out.data, "\"code\":\"E0308\"") != NULL, "extracts E0308");

	hw_buf_free(&out);
}

static void test_list_and_error_paths(void) {
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	CHECK_EQ(hw_ops_test_list("{\"project\":\"holywisp\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"ok\":true") != NULL, "test_list ok:true");
	CHECK(strstr((const char *)out.data, "\"namedSuites\":") != NULL, "test_list has namedSuites");
	CHECK(strstr((const char *)out.data, "\"backboneSuites\":") != NULL, "test_list has backboneSuites");
	CHECK(strstr((const char *)out.data, "\"projects\":[") != NULL, "test_list has projects");

	hw_buf_clear(&out);
	CHECK(hw_ops_build("{\"project\":\"no-such-proj\"}", &out, &is_err) != 0, "build unknown project fails");
	CHECK_EQ(is_err, 1);

	hw_buf_clear(&out);
	CHECK(hw_ops_build("{\"project\":\"holywisp\",\"mode\":\"bogus\"}", &out, &is_err) != 0, "build bad mode fails");
	CHECK_EQ(is_err, 1);

	hw_buf_clear(&out);
	CHECK(hw_ops_test("{\"project\":\"no-such-proj\"}", &out, &is_err) != 0, "test unknown project fails");
	CHECK_EQ(is_err, 1);

	hw_buf_clear(&out);
	CHECK(hw_ops_test_suite("{\"suite\":\"no-such-suite\"}", &out, &is_err) != 0, "test_suite unknown fails");
	CHECK_EQ(is_err, 1);

	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_test_exec("hw_test_list", "{}", &out, &is_err), 1);
	CHECK_EQ(hw_ops_test_exec("hw_other", "{}", &out, &is_err), 0);

	hw_buf_free(&out);
}

int main(void) {
	RUN(test_register);
	RUN(test_diagnose_error);
	RUN(test_list_and_error_paths);
	return 0;
}
