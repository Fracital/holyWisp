/*
 * tests/test_roblox_docs.c - Unit tests for pure C11 Roblox documentation & wiki tools.
 */
#include "holywisp/buf.h"
#include "holywisp/roblox_docs.h"

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_url_construction(void) {
	char url[512];

	CHECK_EQ(hw_rbx_docs_build_doc_url("projects/data-model", url, sizeof(url)), 0);
	CHECK_STR(url, "https://create.roblox.com/docs/projects/data-model.md");

	CHECK_EQ(hw_rbx_docs_build_doc_url("https://create.roblox.com/docs/en-us/reference/engine/classes/Part", url,
	                                   sizeof(url)),
	         0);
	CHECK_STR(url, "https://create.roblox.com/docs/reference/engine/classes/Part.md");

	CHECK_EQ(hw_rbx_docs_build_doc_url("/docs/scripting/scripts.md?foo=1#bar", url, sizeof(url)), 0);
	CHECK_STR(url, "https://create.roblox.com/docs/scripting/scripts.md");

	// Reject path traversal and unrelated hosts.
	CHECK_EQ(hw_rbx_docs_build_doc_url("../etc/passwd", url, sizeof(url)), -1);
	CHECK_EQ(hw_rbx_docs_build_doc_url("https://evil.example/docs/Part", url, sizeof(url)), -1);

	CHECK_EQ(hw_rbx_docs_build_class_doc_url("Part", url, sizeof(url)), 0);
	CHECK_STR(url, "https://create.roblox.com/docs/reference/engine/classes/Part.md");
	CHECK_EQ(hw_rbx_docs_build_class_doc_url("../Part", url, sizeof(url)), -1);

	CHECK_EQ(hw_rbx_docs_build_datatype_doc_url("Vector3", url, sizeof(url)), 0);
	CHECK_STR(url, "https://create.roblox.com/docs/reference/engine/datatypes/Vector3.md");

	CHECK_EQ(hw_rbx_docs_build_enum_doc_url("Enum.PartType", url, sizeof(url)), 0);
	CHECK_STR(url, "https://create.roblox.com/docs/reference/engine/enums/PartType.md");
	CHECK_EQ(hw_rbx_docs_build_enum_doc_url("KeyCode", url, sizeof(url)), 0);
	CHECK_STR(url, "https://create.roblox.com/docs/reference/engine/enums/KeyCode.md");

	CHECK_EQ(hw_rbx_docs_build_wiki_search_url("Builderman & Friends", 5, url, sizeof(url)), 0);
	CHECK(
	    strstr(
	        url,
	        "https://roblox.fandom.com/api.php?action=query&list=search&srsearch=Builderman%20%26%20Friends&srlimit=5") !=
	        NULL,
	    "wiki search url encodes spaces and ampersands");

	CHECK_EQ(hw_rbx_docs_build_wiki_parse_url("History of Roblox", url, sizeof(url)), 0);
	CHECK(strstr(url, "action=parse&page=History%20of%20Roblox&prop=wikitext%7Ccategories%7Cdisplaytitle") != NULL,
	      "wiki parse url encodes title");
}

static void test_cache_key_and_resilience(void) {
	char key1[HW_RBX_DOCS_CACHE_KEY_LEN];
	char key2[HW_RBX_DOCS_CACHE_KEY_LEN];

	CHECK_EQ(hw_rbx_docs_cache_key("doc", "../../etc/passwd?a=1", key1, sizeof(key1)), 0);
	CHECK(strstr(key1, "..") == NULL, "cache key has no dot-dot");
	CHECK(strchr(key1, '/') == NULL, "cache key has no slash");
	CHECK(strncmp(key1, "doc_", 4) == 0, "cache key keeps prefix");
	CHECK(strlen(key1) == 4 + 64 + 6, "cache key is prefix + 64 hex + .cache");

	CHECK_EQ(hw_rbx_docs_cache_key("doc", "../../etc/passwd?a=2", key2, sizeof(key2)), 0);
	CHECK(strcmp(key1, key2) != 0, "distinct inputs produce distinct cache keys");

	char dir_tmpl[] = "/tmp/hw-rbx-cache-test-XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp");

	const char *payload = "{\"hello\":\"roblox\",\"n\":42}";
	CHECK_EQ(hw_rbx_docs_cache_write(dir, key1, payload, strlen(payload), 1000), 0);

	hw_buf out;
	hw_buf_init(&out);
	CHECK_EQ(hw_rbx_docs_cache_read(dir, key1, 60, 1050, &out), 1);
	CHECK_STR((const char *)out.data, payload);

	// Expired entry must be treated as miss.
	CHECK_EQ(hw_rbx_docs_cache_read(dir, key1, 60, 1061, &out), 0);

	// Corrupt payload byte must be treated as miss (SHA-256 mismatch).
	char full[512];
	snprintf(full, sizeof(full), "%s/%s", dir, key1);
	FILE *fp = fopen(full, "r+b");
	CHECK(fp != NULL, "open cache file for corruption");
	CHECK_EQ(fseek(fp, -2, SEEK_END), 0);
	fputc('X', fp);
	fclose(fp);
	CHECK_EQ(hw_rbx_docs_cache_read(dir, key1, 60, 1050, &out), 0);

	// Truncated file must be treated as miss.
	fp = fopen(full, "wb");
	CHECK(fp != NULL, "write truncated cache file");
	fputs("HWRC1 1000 500 0000000000000000000000000000000000000000000000000000000000000000\nshort", fp);
	fclose(fp);
	CHECK_EQ(hw_rbx_docs_cache_read(dir, key1, 60, 1050, &out), 0);

	// Garbage header must be treated as miss.
	fp = fopen(full, "wb");
	CHECK(fp != NULL, "write garbage cache file");
	fputs("NOT_A_CACHE_FILE\n", fp);
	fclose(fp);
	CHECK_EQ(hw_rbx_docs_cache_read(dir, key1, 60, 1050, &out), 0);

	unlink(full);
	rmdir(dir);
	hw_buf_free(&out);
}

static void test_class_dump_parsing(void) {
	static const char *const FIXTURE_DUMP =
	    "{\"Version\":1,\"Classes\":["
	    "{\"Name\":\"Instance\",\"Superclass\":\"<<<ROOT>>>\",\"MemoryCategory\":\"Instances\",\"Members\":["
	    "{\"MemberType\":\"Property\",\"Name\":\"Name\",\"Category\":\"Data\",\"ValueType\":{\"Category\":\"Primitive\",\"Name\":\"string\"},"
	    "\"Security\":{\"Read\":\"None\",\"Write\":\"None\"},\"Serialization\":{\"CanLoad\":true,\"CanSave\":true},\"ThreadSafety\":\"ReadSafe\"},"
	    "{\"MemberType\":\"Function\",\"Name\":\"Destroy\",\"Parameters\":[],\"ReturnType\":{\"Category\":\"Primitive\",\"Name\":\"void\"},"
	    "\"Security\":\"None\",\"ThreadSafety\":\"Unsafe\"},"
	    "{\"MemberType\":\"Event\",\"Name\":\"Destroying\",\"Parameters\":[],\"Security\":\"None\",\"ThreadSafety\":\"ReadSafe\"}"
	    "]},"
	    "{\"Name\":\"BasePart\",\"Superclass\":\"Instance\",\"MemoryCategory\":\"BaseParts\",\"Members\":["
	    "{\"MemberType\":\"Property\",\"Name\":\"Anchored\",\"Category\":\"Behavior\",\"ValueType\":{\"Category\":\"Primitive\",\"Name\":\"bool\"},"
	    "\"Security\":{\"Read\":\"None\",\"Write\":\"None\"},\"Serialization\":{\"CanLoad\":true,\"CanSave\":true},\"ThreadSafety\":\"ReadSafe\"},"
	    "{\"MemberType\":\"Event\",\"Name\":\"Touched\",\"Parameters\":[{\"Name\":\"otherPart\",\"Type\":{\"Category\":\"Class\",\"Name\":\"BasePart\"}}],"
	    "\"Security\":\"None\",\"ThreadSafety\":\"ReadSafe\"}"
	    "]},"
	    "{\"Name\":\"Part\",\"Superclass\":\"BasePart\",\"MemoryCategory\":\"BaseParts\",\"Tags\":[\"NotCreatable\"],\"Members\":["
	    "{\"MemberType\":\"Property\",\"Name\":\"Shape\",\"Category\":\"Part\",\"ValueType\":{\"Category\":\"Enum\",\"Name\":\"PartType\"},"
	    "\"Security\":{\"Read\":\"None\",\"Write\":\"None\"},\"Serialization\":{\"CanLoad\":true,\"CanSave\":false},\"Tags\":[\"NotReplicated\"],\"ThreadSafety\":\"ReadSafe\"},"
	    "{\"MemberType\":\"Property\",\"Name\":\"FormFactor\",\"Category\":\"Part\",\"ValueType\":{\"Category\":\"Enum\",\"Name\":\"FormFactor\"},"
	    "\"Security\":{\"Read\":\"None\",\"Write\":\"None\"},\"Tags\":[\"Deprecated\"]},"
	    "{\"MemberType\":\"Function\",\"Name\":\"GetMass\",\"Parameters\":[],\"ReturnType\":{\"Category\":\"Primitive\",\"Name\":\"float\"},"
	    "\"Security\":\"None\",\"ThreadSafety\":\"ReadSafe\"},"
	    "{\"MemberType\":\"Callback\",\"Name\":\"OnTouchFilter\",\"Parameters\":[],\"ReturnType\":{\"Category\":\"Primitive\",\"Name\":\"bool\"},"
	    "\"Security\":\"PluginSecurity\"}"
	    "]}"
	    "],\"Enums\":["
	    "{\"Name\":\"PartType\",\"Items\":["
	    "{\"Name\":\"Ball\",\"Value\":0},"
	    "{\"Name\":\"Block\",\"Value\":1},"
	    "{\"Name\":\"Capsule\",\"Value\":5,\"Tags\":[\"NotBrowsable\"]}"
	    "]}"
	    "]}";

	static const char *const FIXTURE_CLASS_MD = "---\n"
	                                            "name: Part\n"
	                                            "summary: \"A common type of BasePart.\"\n"
	                                            "---\n"
	                                            "# Class: Part\n"
	                                            "\n"
	                                            "## Description\n"
	                                            "\n"
	                                            "The Part object is a primitive 3D block.\n";

	static const char *const FIXTURE_ENUM_MD = "---\n"
	                                           "name: PartType\n"
	                                           "summary: \"Controls the Part.Shape of an object.\"\n"
	                                           "---\n"
	                                           "## Items\n"
	                                           "| Name | Value | Description |\n"
	                                           "|------|-------|-------------|\n"
	                                           "| `Ball` | 0 | A spherical shape. |\n"
	                                           "| `Block` | 1 | A block shape. |\n";

	hw_buf out;
	hw_buf_init(&out);
	char err[256] = "";

	// Own members only, JSON mode.
	CHECK_EQ(hw_rbx_docs_parse_class_dump(FIXTURE_DUMP, "Part", FIXTURE_CLASS_MD, 0, 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)out.data, "\"inheritance\":[\"Part\",\"BasePart\",\"Instance\"]") != NULL,
	      "inheritance chain parsed in order");
	CHECK(strstr((const char *)out.data, "\"summary\":\"A common type of BasePart.\"") != NULL,
	      "summary merged from md");
	CHECK(strstr((const char *)out.data, "\"properties\":[{\"name\":\"Shape\"") != NULL,
	      "Shape classified as property");
	CHECK(strstr((const char *)out.data, "\"name\":\"FormFactor\"") != NULL, "FormFactor present");
	CHECK(strstr((const char *)out.data, "\"deprecated\":true") != NULL, "Deprecated tag sets deprecated=true");
	CHECK(strstr((const char *)out.data, "\"methods\":[{\"name\":\"GetMass\"") != NULL, "GetMass classified as method");
	CHECK(strstr((const char *)out.data, "\"callbacks\":[{\"name\":\"OnTouchFilter\"") != NULL,
	      "OnTouchFilter classified as callback");
	CHECK(strstr((const char *)out.data, "\"name\":\"Anchored\"") == NULL,
	      "inherited member omitted when include_inherited=0");

	// Include inherited members.
	CHECK_EQ(hw_rbx_docs_parse_class_dump(FIXTURE_DUMP, "part", NULL, 1, 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)out.data, "\"name\":\"Anchored\",\"definedIn\":\"BasePart\"") != NULL,
	      "inherited BasePart property included");
	CHECK(strstr((const char *)out.data, "\"events\":[{\"name\":\"Touched\"") != NULL,
	      "inherited BasePart event classified as event");
	CHECK(strstr((const char *)out.data, "\"name\":\"Destroy\",\"definedIn\":\"Instance\"") != NULL,
	      "inherited Instance method included");

	// Enum parsing with Enum. prefix and Markdown description enrichment.
	CHECK_EQ(hw_rbx_docs_parse_enum_dump(FIXTURE_DUMP, "Enum.PartType", FIXTURE_ENUM_MD, 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)out.data, "\"name\":\"PartType\"") != NULL, "enum name stripped Enum. prefix");
	CHECK(strstr((const char *)out.data, "\"name\":\"Ball\",\"value\":0,\"description\":\"A spherical shape.\"") !=
	          NULL,
	      "Ball enriched with description");
	CHECK(strstr((const char *)out.data, "\"name\":\"Capsule\",\"value\":5,\"tags\":\"NotBrowsable\"") != NULL,
	      "Capsule tags preserved");

	hw_buf_free(&out);
}

static void test_sitemap_doc_and_wiki_parsing(void) {
	static const char *const FIXTURE_SITEMAP =
	    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><urlset>"
	    "<url><loc>https://create.roblox.com/docs/id-id/projects/data-model</loc></url>"
	    "<url><loc>https://create.roblox.com/docs/projects/data-model</loc></url>"
	    "<url><loc>https://create.roblox.com/docs/reference/engine/classes/Part</loc></url>"
	    "<url><loc>https://create.roblox.com/docs/reference/engine/enums/PartType</loc></url>"
	    "</urlset>";

	hw_buf out;
	hw_buf_init(&out);
	char err[256] = "";

	CHECK_EQ(hw_rbx_docs_parse_sitemap_search(FIXTURE_SITEMAP, "data model", 5, 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)out.data, "\"count\":1") != NULL, "localized id-id url filtered out");
	CHECK(strstr((const char *)out.data, "https://create.roblox.com/docs/projects/data-model") != NULL,
	      "English data-model url matched");

	static const char *const FIXTURE_DOC = "---\n"
	                                       "title: \"Data model\"\n"
	                                       "description: \"Explains the hierarchy of objects.\"\n"
	                                       "last_updated: 2026-12-18T21:25:16Z\n"
	                                       "---\n"
	                                       "# Data model\n"
	                                       "\n"
	                                       "Every place is represented by a data model.\n"
	                                       "\n"
	                                       "## Objects\n"
	                                       "```lua\n"
	                                       "# not a heading\n"
	                                       "```\n"
	                                       "### Scripts\n"
	                                       "Scripts run Luau.\n";

	CHECK_EQ(hw_rbx_docs_parse_doc_md(FIXTURE_DOC, "https://create.roblox.com/docs/projects/data-model.md", 1, &out,
	                                  err, sizeof(err)),
	         0);
	CHECK(strstr((const char *)out.data, "\"title\":\"Data model\"") != NULL, "doc title parsed");
	CHECK(strstr((const char *)out.data, "\"headings\":[\"Data model\",\"Objects\",\"Scripts\"]") != NULL,
	      "headings parsed and code fences ignored");

	static const char *const FIXTURE_WIKI =
	    "{\"parse\":{\"title\":\"Roblox\",\"pageid\":110591,"
	    "\"categories\":[{\"category\":\"Hidden_cat\",\"hidden\":true},{\"category\":\"Video_games\"}],"
	    "\"wikitext\":\"{{Infobox|a=1}}\\n'''Roblox''' is an [[online game]] platform.<ref>cite</ref>\\n[[File:Logo.png]]\\n\"}}";

	CHECK_EQ(hw_rbx_docs_parse_wiki_page(FIXTURE_WIKI, 1, 1, &out, err, sizeof(err)), 0);
	CHECK(strstr((const char *)out.data, "\"categories\":[\"Video games\"]") != NULL,
	      "hidden category skipped and '_' replaced with space");
	CHECK(strstr((const char *)out.data, "\"summary\":\"Roblox is an online game platform.\"") != NULL,
	      "wikitext templates, links, refs, and bold quotes stripped");
	CHECK(strstr((const char *)out.data, "\"wikitext\":") != NULL, "raw wikitext included when requested");

	hw_buf_free(&out);
}

int main(void) {
	RUN(test_url_construction);
	RUN(test_cache_key_and_resilience);
	RUN(test_class_dump_parsing);
	RUN(test_sitemap_doc_and_wiki_parsing);
	return 0;
}
