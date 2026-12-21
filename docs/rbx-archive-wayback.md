# Wayback Machine Era Metadata Extraction (`tools/rbx-archive/metadata.jsonl`)

Exact per-epoch Roblox game metadata recovered from Internet Archive Wayback Machine captures.
Absent fields in any epoch are explicitly recorded in `absent_fields` and never fabricated.

## Summary

- **Total metadata rows (`metadata.jsonl`)**: `106` across all 5 eras (`2007-2010` through `2023-2026`)
- **Canonical games in `games.json`**: `51495` (`34353` with known `place_id`)
- **Attempted priority batch coverage**: `24` / `25` (**96.0%** recovered, `1` unrecoverable)
- **Full catalog coverage**: `24` / `34353` (**0.07%** of all `place_id` games; bounded by `web.archive.org` ~15 req/min IP rate limit, resumable via `--skip-done`)
- **Distinct place IDs recovered**: `23`

## Per-Field Recoverability by Era

| Field | Total | 2007-2010 (n=8) | 2011-2014 (n=8) | 2015-2018 (n=19) | 2019-2022 (n=38) | 2023-2026 (n=33) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `title` | 106/106 (100%) | 8/8 (100%) | 8/8 (100%) | 19/19 (100%) | 38/38 (100%) | 33/33 (100%) |
| `description` | 95/106 (90%) | 2/8 (25%) | 5/8 (62%) | 18/19 (95%) | 37/38 (97%) | 33/33 (100%) |
| `creator_name` | 100/106 (94%) | 8/8 (100%) | 3/8 (38%) | 18/19 (95%) | 38/38 (100%) | 33/33 (100%) |
| `creator_user_id` | 72/106 (68%) | 8/8 (100%) | 3/8 (38%) | 11/19 (58%) | 23/38 (61%) | 27/33 (82%) |
| `visits` | 84/106 (79%) | 7/8 (88%) | 0/8 (0%) | 18/19 (95%) | 38/38 (100%) | 21/33 (64%) |
| `playing` | 63/106 (59%) | 0/8 (0%) | 0/8 (0%) | 4/19 (21%) | 38/38 (100%) | 21/33 (64%) |
| `likes` | 20/106 (19%) | 0/8 (0%) | 3/8 (38%) | 17/19 (89%) | 0/38 (0%) | 0/33 (0%) |
| `dislikes` | 20/106 (19%) | 0/8 (0%) | 3/8 (38%) | 17/19 (89%) | 0/38 (0%) | 0/33 (0%) |
| `favorited_count` | 66/106 (62%) | 7/8 (88%) | 0/8 (0%) | 0/19 (0%) | 38/38 (100%) | 21/33 (64%) |
| `created_date` | 75/106 (71%) | 2/8 (25%) | 0/8 (0%) | 18/19 (95%) | 38/38 (100%) | 17/33 (52%) |
| `updated_date` | 90/106 (85%) | 8/8 (100%) | 8/8 (100%) | 19/19 (100%) | 38/38 (100%) | 17/33 (52%) |
| `max_players` | 72/106 (68%) | 0/8 (0%) | 0/8 (0%) | 18/19 (95%) | 37/38 (97%) | 17/33 (52%) |
| `price` | 58/106 (55%) | 6/8 (75%) | 8/8 (100%) | 19/19 (100%) | 25/38 (66%) | 0/33 (0%) |
| `genre` | 78/106 (74%) | 2/8 (25%) | 3/8 (38%) | 18/19 (95%) | 38/38 (100%) | 17/33 (52%) |
| `thumbnail_url` | 103/106 (97%) | 8/8 (100%) | 5/8 (62%) | 19/19 (100%) | 38/38 (100%) | 33/33 (100%) |
| `screenshot_urls` | 34/106 (32%) | 0/8 (0%) | 0/8 (0%) | 8/19 (42%) | 26/38 (68%) | 0/33 (0%) |
| `gamepasses` | 0/106 (0%) | 0/8 (0%) | 0/8 (0%) | 0/19 (0%) | 0/38 (0%) | 0/33 (0%) |
| `badges` | 2/106 (2%) | 0/8 (0%) | 0/8 (0%) | 2/19 (11%) | 0/38 (0%) | 0/33 (0%) |
| `is_published` | 105/106 (99%) | 7/8 (88%) | 8/8 (100%) | 19/19 (100%) | 38/38 (100%) | 33/33 (100%) |
| `copying_allowed` | 47/106 (44%) | 7/8 (88%) | 0/8 (0%) | 0/19 (0%) | 12/38 (32%) | 28/33 (85%) |
| `comments_count` | 5/106 (5%) | 5/8 (62%) | 0/8 (0%) | 0/19 (0%) | 0/38 (0%) | 0/33 (0%) |
| `last_update_note` | 0/106 (0%) | 0/8 (0%) | 0/8 (0%) | 0/19 (0%) | 0/38 (0%) | 0/33 (0%) |

## Capture-Timestamp Coverage per Game

| Canonical Title | Place ID | Captures | Earliest | Latest | Years Covered | URL Shapes |
| --- | ---: | ---: | --- | --- | --- | --- |
| Apocalypse Rising | `1600503` | 5 | `20080501132401` | `20230110141050` | 2008, 2014, 2017, 2020, 2023 | Item.aspx, games-slug, slug-place |
| Arsenal | `286090429` | 5 | `20190109030315` | `20230101064252` | 2019, 2020, 2021, 2022, 2023 | games-slug |
| Blox Fruits | `2753915549` | 5 | `20201122122222` | `20250111124003` | 2020, 2022, 2023, 2024, 2025 | games-slug |
| Brookhaven RP | `4924922222` | 5 | `20200616111843` | `20240101022822` | 2020, 2021, 2022, 2023, 2024 | games-slug |
| Build A Boat For Treasure | `537413528` | 5 | `20170925155856` | `20250101054535` | 2017, 2019, 2021, 2023, 2025 | games-slug |
| Classic Crossroads | `1818` | 5 | `20080430095543` | `20250104174251` | 2008, 2016, 2019, 2022, 2025 | Item.aspx, games-slug |
| Da Hood | `2788229376` | 5 | `20190726024255` | `20230104074804` | 2019, 2020, 2021, 2022, 2023 | games-slug |
| Doomspire Brickbattle | `1215581239` | 5 | `20180507061509` | `20260102001113` | 2018, 2020, 2022, 2024, 2026 | games-slug |
| DOORS | `6516141723` | 5 | `20220810205131` | `20260104223452` | 2022, 2023, 2024, 2025, 2026 | games-slug |
| Emergency Response Liberty County | `2534724415` | 5 | `20190323220619` | `20230102132153` | 2019, 2020, 2021, 2022, 2023 | games-slug |
| Jailbreak NEWS | `606849621` | 5 | `20170523013550` | `20250101185222` | 2017, 2019, 2021, 2023, 2025 | games-wild |
| MeepCity | `370731277` | 5 | `20160302012414` | `20240102043508` | 2016, 2018, 2020, 2022, 2024 | games-slug |
| Murder Mystery 2 | `142823291` | 5 | `20150306060243` | `20230101165312` | 2015, 2017, 2019, 2021, 2023 | games-slug |
| My House | `36025` | 5 | `20150622130944` | `20220813173526` | 2015, 2016, 2020, 2021, 2022 | games-wild |
| Natural Disaster Survival | `189707` | 5 | `20080705160543` | `20240101145705` | 2008, 2012, 2016, 2020, 2024 | Item.aspx, games-slug, slug-place |
| Paintball | `3740380` | 5 | `20100107001123` | `20160607151524` | 2010, 2012, 2013, 2015, 2016 | Item.aspx, games-slug, slug-place |
| Piggy | `4623386862` | 5 | `20220129143353` | `20260109113714` | 2022, 2023, 2024, 2025, 2026 | games-slug |
| Pirates 1 | `3137940` | 5 | `20140906030302` | `20260203182556` | 2014, 2015, 2016, 2020, 2026 | games-slug, slug-place |
| Work at a Pizza Place | `192800` | 5 | `20080411061521` | `20240101185126` | 2008, 2012, 2016, 2020, 2024 | Item.aspx, games-slug, slug-place |
| Prison Life | `155615604` | 4 | `20230212002832` | `20260103021433` | 2023, 2024, 2025, 2026 | games-slug |
| Natural Disaster Survival__sha1-cca86f6c60 | `189707` | 2 | `20090108151845` | `20100107012244` | 2009, 2010 | Item.aspx |
| Survive The Disasters | `2987243` | 2 | `20090615051841` | `20160115135944` | 2009, 2016 | Item.aspx, games-slug |
| Welcome to the Town of Robloxia | `342910` | 2 | `20140906004516` | `20140909111022` | 2014 | slug-place |
| Jaws | `3637240` | 1 | `20150618031827` | `20150618031827` | 2015 | games-slug |

## Unrecoverable Games

| Canonical Title | Place ID | Reason |
| --- | ---: | --- |
| Survive a Plane Crash | `3964309` | `no_200_captures_in_cdx_or_available` |

