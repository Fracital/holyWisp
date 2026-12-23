/*
 * tests/test_rcc_equip_regression.c - POST /rcc/internal/debug/rooms/<id>/equip (what the
 * live_equip_tool MCP tool calls) must return and must not stop the room answering.
 *
 * An older build took the room mutex in the route and again in session_set_equipped_tool, so the first
 * equip on a room with two synced players never returned. This test posts three equips to such a room,
 * each in its own thread, and exits 1 if one has not returned after 5 s. The room and its two players
 * come from the helpers in test_rcc_verify.c, which come from test_rcc_faststart.c.
 */
int verify_main(int argc, char **argv); // the entry point of test_rcc_verify.c, renamed below
#define HW_VERIFY_MAIN verify_main
#include "test_rcc_verify.c"

int main(void) {
	char *argv[] = {(char *)"test_rcc_equip_regression", (char *)"--equip-regression", NULL};
	return verify_main(2, argv);
}
