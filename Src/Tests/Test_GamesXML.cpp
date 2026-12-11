/**
 ** Supermodel
 ** A Sega Model Series Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * Test_GamesXML.cpp
 *
 * Checks that Config/Games.xml loads without errors, using the same GameLoader
 * as the emulator. GameLoader reports, among other things, a missing size and
 * two different files with the same name in a parent/clone family: a merged ROM
 * set keeps the parent and its clones in one zip file, so a clone must not use
 * a parent's file name for a file with other contents. A few small definitions
 * check that GameLoader still detects that case. Other small definitions check
 * that GameLoader reads patch sets, expected values, and overlays, and resolves
 * the Patches setting.
 *
 * "make tests" builds and runs it with the other unit tests, from the top
 * directory. The path of the XML file to check can be given as an argument. The
 * program exits with 0 if all tests pass.
 */

#include "GameLoader.h"
#include "OSD/Logger.h"

#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

static int s_failures = 0;

static void Check(const char *what, bool ok)
{
  if (!ok)
  {
    printf("  FAILED: %s\n", what);
    s_failures++;
  }
}

static void Test(const char *name, void (*test)())
{
  printf("%s\n", name);
  fflush(stdout);
  int before = s_failures;
  test();
  printf("  %s\n", s_failures == before ? "passed" : "FAILED");
  fflush(stdout);
}

// Keeps GameLoader's error messages, so that a test can print them and check
// what was reported
class CErrorCollector: public CLogger
{
public:
  std::vector<std::string> errors;

  void DebugLog(const char *, va_list) override
  {
  }

  void InfoLog(const char *, va_list) override
  {
  }

  void ErrorLog(const char *fmt, va_list vl) override
  {
    char message[4096];
    vsnprintf(message, sizeof(message), fmt, vl);
    errors.push_back(message);
  }

  bool HasErrorContaining(const std::string &text) const
  {
    for (auto &error: errors)
    {
      if (error.find(text) != std::string::npos)
        return true;
    }
    return false;
  }

  void Print() const
  {
    for (auto &error: errors)
      printf("  error: %s\n", error.c_str());
  }
};

struct LoadResult
{
  bool xml_errors = true;
  size_t num_games = 0;
  std::map<std::string, Game> games;
  CErrorCollector log;
};

static LoadResult LoadXMLFile(const std::string &filename, const std::string &overlay_directory = "")
{
  LoadResult result;
  auto collector = std::make_shared<CErrorCollector>();
  SetLogger(collector);
  GameLoader loader(filename, overlay_directory);
  SetLogger(nullptr);
  result.xml_errors = loader.HasXMLErrors();
  result.num_games = loader.GetGames().size();
  result.games = loader.GetGames();
  result.log = *collector;
  return result;
}

// Returns the game's patch set with the given name, or nullptr
static const Game::PatchSet *FindPatchSet(const LoadResult &result, const std::string &game, const std::string &name)
{
  auto it = result.games.find(game);
  if (it == result.games.end())
    return nullptr;
  for (auto &patch_set: it->second.patch_sets)
  {
    if (patch_set.name == name)
      return &patch_set;
  }
  return nullptr;
}

/******************************************************************************
 Config/Games.xml
******************************************************************************/

static std::string s_gamesXMLFile = "Config/Games.xml";

static void TestGamesXMLLoads()
{
  LoadResult result = LoadXMLFile(s_gamesXMLFile);
  result.log.Print();
  Check("the file loads without errors", !result.xml_errors && result.log.errors.empty());
  Check("the file defines games", result.num_games > 0);
  printf("  %zu games in %s\n", result.num_games, s_gamesXMLFile.c_str());
}

static void TestGamesXMLPatchSets()
{
  // The optional patches of Games.xml are patch sets with these defaults
  LoadResult result = LoadXMLFile(s_gamesXMLFile);
  const Game::PatchSet *forest = FindPatchSet(result, "srally2", "forest_course");
  const Game::PatchSet *region = FindPatchSet(result, "magtruck", "region_change");
  const Game::PatchSet *debug = FindPatchSet(result, "scudau", "debug_menu");
  Check("srally2 has forest_course", forest != nullptr);
  Check("forest_course is off by default", forest && !forest->default_on);
  Check("forest_course has its 35 patches", forest && forest->patches_by_region.count("crom") && forest->patches_by_region.at("crom").size() == 35);
  Check("magtruck has region_change", region != nullptr);
  Check("region_change is on by default", region && region->default_on);
  Check("scudau has debug_menu", debug != nullptr);
}

/******************************************************************************
 File names in a parent/clone family
******************************************************************************/

struct ROMFile
{
  const char *name;
  const char *crc32;
};

// A Model 1 game with one region, as in Games.xml. patches is the contents of
// a <patches> element, if not empty.
static std::string GameXML(const std::string &name, const std::string &parent, const std::vector<ROMFile> &files, const std::string &patches = "")
{
  std::string xml = "  <game name=\"" + name + "\"" + (parent.empty() ? "" : " parent=\"" + parent + "\"") + ">\n";
  xml += "    <identity>\n";
  xml += "      <title>" + name + "</title>\n";
  xml += "      <version></version>\n";
  xml += "      <manufacturer>Sega</manufacturer>\n";
  xml += "      <year>1992</year>\n";
  xml += "    </identity>\n";
  xml += "    <hardware>\n";
  xml += "      <platform>Sega Model 1</platform>\n";
  xml += "    </hardware>\n";
  xml += "    <roms>\n";
  if (!patches.empty())
    xml += "      <patches>\n" + patches + "      </patches>\n";
  xml += "      <region name=\"rom_main\" stride=\"2\" chunk_size=\"1\">\n";
  int offset = 0;
  for (auto &file: files)
  {
    xml += "        <file offset=\"" + std::to_string(offset++) + "\" name=\"" + file.name + "\" crc32=\"" + file.crc32 + "\" size=\"0x80000\" />\n";
  }
  xml += "      </region>\n";
  xml += "    </roms>\n";
  xml += "  </game>\n";
  return xml;
}

// Writes the games to a temporary XML file and loads it
static LoadResult LoadGames(const std::vector<std::string> &games, const std::string &overlay_directory = "")
{
  std::filesystem::path path = std::filesystem::temp_directory_path() / "Supermodel_Test_GamesXML.xml";
  {
    std::ofstream file(path);
    file << "<games>\n";
    for (auto &game: games)
      file << game;
    file << "</games>\n";
  }
  LoadResult result = LoadXMLFile(path.string(), overlay_directory);
  std::error_code ec;
  std::filesystem::remove(path, ec);
  return result;
}

// Writes the overlays (contents by game name) to a temporary directory and
// loads the games with them
static LoadResult LoadGamesWithOverlays(const std::vector<std::string> &games, const std::map<std::string, std::string> &overlays)
{
  std::filesystem::path directory = std::filesystem::temp_directory_path() / "Supermodel_Test_GamesXML_Overlays";
  std::error_code ec;
  std::filesystem::remove_all(directory, ec);
  std::filesystem::create_directory(directory, ec);
  for (auto &v: overlays)
  {
    std::ofstream file(directory / (v.first + ".xml"));
    file << v.second;
  }
  LoadResult result = LoadGames(games, directory.string());
  std::filesystem::remove_all(directory, ec);
  return result;
}

// An overlay for one game. patches is the contents of its <patches> element.
static std::string OverlayXML(const std::string &name, const std::string &patches)
{
  return
    "<games>\n"
    "  <game name=\"" + name + "\">\n"
    "    <roms>\n"
    "      <patches>\n" + patches +
    "      </patches>\n"
    "    </roms>\n"
    "  </game>\n"
    "</games>\n";
}

static const std::vector<ROMFile> s_parentFiles = { { "epr-14882.14", "0x547D75AD" }, { "epr-14883.15", "0x6BFAD8B1" } };

static void TestUniqueNames()
{
  // The fix for the case below: the clone's names have the set's name as a prefix
  LoadResult result = LoadGames({
    GameXML("vr", "", s_parentFiles),
    GameXML("vrext", "vr", { { "vrext-epr-14882.14", "0x696B7146" }, { "vrext-epr-14883.15", "0x02F8B3AF" } })
  });
  result.log.Print();
  Check("the definitions load without errors", !result.xml_errors && result.log.errors.empty());
  Check("both games are defined", result.num_games == 2);
}

static void TestCloneSharesParentFile()
{
  // A file that a clone has in common with its parent may have the same name
  LoadResult result = LoadGames({
    GameXML("vr", "", s_parentFiles),
    GameXML("vrext", "vr", { { "epr-14882.14", "0x547D75AD" }, { "vrext-epr-14883.15", "0x02F8B3AF" } })
  });
  result.log.Print();
  Check("the definitions load without errors", !result.xml_errors && result.log.errors.empty());
}

static void TestCloneReusesParentName()
{
  // The case that vrext had: the clone's files have the names of the parent's
  // files, with other contents
  LoadResult result = LoadGames({
    GameXML("vr", "", s_parentFiles),
    GameXML("vrext", "vr", { { "epr-14882.14", "0x696B7146" }, { "epr-14883.15", "0x02F8B3AF" } })
  });
  Check("the definitions have errors", result.xml_errors);
  Check("the error names the file", result.log.HasErrorContaining("File 'epr-14882.14'"));
  Check("the error says that the names are the same", result.log.HasErrorContaining("have the same name"));
}

static void TestClonesReuseOneName()
{
  // Two clones of one parent, as vrextsat and vrextps2 were, with one name for
  // different files that the parent doesn't have
  LoadResult result = LoadGames({
    GameXML("vr", "", s_parentFiles),
    GameXML("vrextsat", "vr", { { "ext-epr-14882.14", "0x696B7146" } }),
    GameXML("vrextps2", "vr", { { "ext-epr-14882.14", "0x2DEE92A7" } })
  });
  Check("the definitions have errors", result.xml_errors);
  Check("the error says that the names are the same", result.log.HasErrorContaining("have the same name"));
}

static void TestUnrelatedGamesShareName()
{
  // Games that aren't in one family are in different zip files, so a name may
  // be used again
  LoadResult result = LoadGames({
    GameXML("vr", "", s_parentFiles),
    GameXML("vf", "", { { "epr-14882.14", "0x696B7146" }, { "epr-14883.15", "0x02F8B3AF" } })
  });
  result.log.Print();
  Check("the definitions load without errors", !result.xml_errors && result.log.errors.empty());
}

/******************************************************************************
 Patch sets
******************************************************************************/

static const std::string s_patchSetsXML =
  "        <patch region=\"rom_main\" bits=\"16\" offset=\"0x10\" value=\"0x1234\" />\n"
  "        <patchset name=\"on_set\" default=\"on\" description=\"On by default\">\n"
  "          <patch region=\"rom_main\" bits=\"32\" offset=\"0x100\" value=\"0x60000000\" />\n"
  "          <patch region=\"rom_main\" bits=\"8\" offset=\"0x200\" value=\"0x12\" />\n"
  "        </patchset>\n"
  "        <patchset name=\"off_set\">\n"
  "          <patch region=\"rom_main\" bits=\"32\" offset=\"0x300\" value=\"0xDEADBEEF\" />\n"
  "        </patchset>\n";

static void TestPatchSets()
{
  LoadResult result = LoadGames({ GameXML("vr", "", s_parentFiles, s_patchSetsXML) });
  result.log.Print();
  Check("the definitions load without errors", !result.xml_errors && result.log.errors.empty());
  Check("the game has two patch sets", result.games.count("vr") && result.games["vr"].patch_sets.size() == 2);
  const Game::PatchSet *on_set = FindPatchSet(result, "vr", "on_set");
  const Game::PatchSet *off_set = FindPatchSet(result, "vr", "off_set");
  Check("on_set is defined", on_set != nullptr);
  Check("off_set is defined", off_set != nullptr);
  if (!on_set || !off_set)
    return;
  Check("the order is the order of the XML file", result.games["vr"].patch_sets[0].name == "on_set");
  Check("default=\"on\" is on", on_set->default_on);
  Check("no default is off", !off_set->default_on);
  Check("the description is read", on_set->description == "On by default");
  Check("no description is empty", off_set->description.empty());
  Check("on_set has two patches", on_set->patches_by_region.count("rom_main") && on_set->patches_by_region.at("rom_main").size() == 2);
  if (on_set->patches_by_region.count("rom_main") && on_set->patches_by_region.at("rom_main").size() == 2)
  {
    auto &patch = on_set->patches_by_region.at("rom_main")[0];
    Check("the patch is read", patch.offset == 0x100 && patch.value == 0x60000000 && patch.bits == 32);
  }
  Check("off_set has one patch", off_set->patches_by_region.count("rom_main") && off_set->patches_by_region.at("rom_main").size() == 1);
}

static void TestInvalidPatchSets()
{
  LoadResult result = LoadGames({ GameXML("vr", "", s_parentFiles,
    "        <patchset name=\"a\" default=\"on\">\n"
    "          <patch region=\"rom_main\" bits=\"8\" offset=\"0\" value=\"0\" />\n"
    "        </patchset>\n"
    "        <patchset name=\"a\">\n"
    "          <patch region=\"rom_main\" bits=\"8\" offset=\"1\" value=\"0\" />\n"
    "        </patchset>\n"
    "        <patchset name=\"bad-name\">\n"
    "          <patch region=\"rom_main\" bits=\"8\" offset=\"2\" value=\"0\" />\n"
    "        </patchset>\n"
    "        <patchset name=\"bad_default\" default=\"yes\">\n"
    "          <patch region=\"rom_main\" bits=\"8\" offset=\"3\" value=\"0\" />\n"
    "        </patchset>\n"
    "        <patchset name=\"empty\" />\n"
    "        <patchset default=\"on\" />\n") });
  Check("a redefinition is reported", result.log.HasErrorContaining("redefinition of patch set 'a'"));
  Check("an invalid name is reported", result.log.HasErrorContaining("patch set 'bad-name'"));
  Check("an invalid default is reported", result.log.HasErrorContaining("invalid default 'yes'"));
  Check("an empty patch set is reported", result.log.HasErrorContaining("'empty' in 'vr' has no patches"));
  Check("a missing name is reported", result.log.HasErrorContaining("<patchset> tag is missing required attribute 'name'"));
  const Game::PatchSet *a = FindPatchSet(result, "vr", "a");
  const Game::PatchSet *bad_default = FindPatchSet(result, "vr", "bad_default");
  Check("the first definition is kept", a && a->default_on && a->patches_by_region.at("rom_main")[0].offset == 0);
  Check("the patch set with the invalid name is ignored", FindPatchSet(result, "vr", "bad-name") == nullptr);
  Check("an invalid default is off", bad_default && !bad_default->default_on);
  Check("only valid names are kept", result.games["vr"].patch_sets.size() == 3);
}

static void TestCloneDoesNotInheritPatchSets()
{
  LoadResult result = LoadGames({
    GameXML("vr", "", s_parentFiles, s_patchSetsXML),
    GameXML("vrext", "vr", { { "vrext-epr-14882.14", "0x696B7146" } })
  });
  result.log.Print();
  Check("the definitions load without errors", !result.xml_errors && result.log.errors.empty());
  Check("the parent has patch sets", result.games["vr"].patch_sets.size() == 2);
  Check("the clone has none", result.games["vrext"].patch_sets.empty());
}

static void TestResolvePatchSets()
{
  LoadResult result = LoadGames({ GameXML("vr", "", s_parentFiles, s_patchSetsXML) });
  const Game &game = result.games["vr"];
  using Names = std::set<std::string>;

  auto collector = std::make_shared<CErrorCollector>();
  SetLogger(collector);
  Check("no changes give the defaults", GameLoader::ResolvePatchSets(game, "", true) == Names{ "on_set" });
  Check("+name turns a patch set on", GameLoader::ResolvePatchSets(game, "+off_set", true) == Names{ "on_set", "off_set" });
  Check("a bare name turns a patch set on", GameLoader::ResolvePatchSets(game, "off_set", true) == Names{ "on_set", "off_set" });
  Check("-name turns a patch set off", GameLoader::ResolvePatchSets(game, "-on_set", true) == Names{});
  Check("commas and spaces separate changes", GameLoader::ResolvePatchSets(game, " -on_set ,+off_set", true) == Names{ "off_set" });
  Check("a later change overrides an earlier one", GameLoader::ResolvePatchSets(game, "-on_set, +on_set", true) == Names{ "on_set" });
  Check("no unknown names were reported yet", collector->errors.empty());
  Check("an unknown name is ignored", GameLoader::ResolvePatchSets(game, "+unknown", true) == Names{ "on_set" });
  Check("an unknown name is reported", collector->HasErrorContaining("unknown patch set 'unknown'"));
  collector->errors.clear();
  GameLoader::ResolvePatchSets(game, "+unknown", false);
  Check("without log_errors, nothing is reported", collector->errors.empty());
  SetLogger(nullptr);

  Check("the defaults need no changes", GameLoader::PatchSetChanges(game, Names{ "on_set" }).empty());
  Check("changes are relative to the defaults", GameLoader::PatchSetChanges(game, Names{ "off_set" }) == "-on_set, +off_set");
  Check("changes resolve to the same patch sets", GameLoader::ResolvePatchSets(game, GameLoader::PatchSetChanges(game, Names{ "off_set" }), false) == Names{ "off_set" });
}

static void TestApplyPatchSets()
{
  LoadResult result = LoadGames({ GameXML("vr", "", s_parentFiles, s_patchSetsXML) });
  const Game &game = result.games["vr"];
  auto collector = std::make_shared<CErrorCollector>();
  SetLogger(collector);
  ROMSet rom_set;
  rom_set.rom_by_region["rom_main"].patches.push_back(ROM::BigEndianPatch(0x10, 0x1234, 16));  // the loose patch
  GameLoader::ApplyPatchSets(&rom_set, game, "+off_set");
  SetLogger(nullptr);
  auto &patches = rom_set.rom_by_region["rom_main"].patches;
  Check("the patches of both sets are added after the loose patch", patches.size() == 4 && patches[0].offset == 0x10 && patches[1].offset == 0x100 && patches[3].offset == 0x300);
  Check("no errors are reported", collector->errors.empty());
}

/******************************************************************************
 Expected values
******************************************************************************/

static void TestExpectedValues()
{
  LoadResult result = LoadGames({ GameXML("vr", "", s_parentFiles,
    "        <patchset name=\"match\" default=\"on\">\n"
    "          <patch region=\"rom_main\" bits=\"32\" offset=\"0\" value=\"0\" expect=\"0x01020304\" />\n"
    "          <patch region=\"rom_main\" bits=\"8\" offset=\"6\" value=\"0\" />\n"
    "        </patchset>\n"
    "        <patchset name=\"mismatch\" default=\"on\">\n"
    "          <patch region=\"rom_main\" bits=\"8\" offset=\"4\" value=\"0\" expect=\"0x05\" />\n"
    "          <patch region=\"rom_main\" bits=\"8\" offset=\"5\" value=\"0\" expect=\"0xFF\" />\n"
    "        </patchset>\n") });
  result.log.Print();
  Check("the definitions load without errors", !result.xml_errors && result.log.errors.empty());
  const Game::PatchSet *match = FindPatchSet(result, "vr", "match");
  Check("the patch set is defined", match && match->patches_by_region.count("rom_main") && match->patches_by_region.at("rom_main").size() == 2);
  if (!match || !match->patches_by_region.count("rom_main") || match->patches_by_region.at("rom_main").size() != 2)
    return;
  auto &patches = match->patches_by_region.at("rom_main");
  Check("expect is read", patches[0].has_expected && patches[0].expected == 0x01020304);
  Check("no expect gives no expected value", !patches[1].has_expected);

  ROM rom;
  rom.data = std::shared_ptr<uint8_t>(new uint8_t[8] { 1, 2, 3, 4, 5, 6, 7, 8 }, std::default_delete<uint8_t[]>());
  rom.size = 8;
  uint64_t value = 0;
  Check("a value is read in big endian order", rom.Read(&value, 0, 32) && value == 0x01020304);
  Check("the last bytes can be read", rom.Read(&value, 6, 16) && value == 0x0708);
  Check("a value past the end cannot be read", !rom.Read(&value, 6, 32));

  auto collector = std::make_shared<CErrorCollector>();
  SetLogger(collector);
  ROMSet rom_set;
  rom_set.rom_by_region["rom_main"] = rom;
  GameLoader::ApplyPatchSets(&rom_set, result.games["vr"], "");
  SetLogger(nullptr);
  auto &applied = rom_set.rom_by_region["rom_main"].patches;
  Check("only the patch set with the expected values is added", applied.size() == 2 && applied[0].offset == 0 && applied[1].offset == 6);
  Check("the ignored patch set is reported", collector->HasErrorContaining("Ignoring patch set 'mismatch'"));
  Check("the report gives the value of the ROM", collector->HasErrorContaining("contains 0x06, not the expected 0xff"));
}

/******************************************************************************
 Overlays
******************************************************************************/

static void TestOverlayPatchSets()
{
  LoadResult result = LoadGamesWithOverlays({ GameXML("vr", "", s_parentFiles, s_patchSetsXML) }, {
    { "vr", OverlayXML("vr",
      "        <patch region=\"rom_main\" bits=\"8\" offset=\"0x20\" value=\"0\" />\n"
      "        <patchset name=\"off_set\" default=\"on\" description=\"Replaced\">\n"
      "          <patch region=\"rom_main\" bits=\"8\" offset=\"0x400\" value=\"0\" />\n"
      "          <patch region=\"rom_main\" bits=\"8\" offset=\"0x401\" value=\"0\" />\n"
      "        </patchset>\n"
      "        <patchset name=\"new_set\">\n"
      "          <patch region=\"rom_main\" bits=\"8\" offset=\"0x500\" value=\"0\" />\n"
      "        </patchset>\n") } });
  Check("the definitions load without errors", !result.xml_errors);
  Check("the only message is the replacement", result.log.errors.size() == 1);
  Check("the replacement names the overlay", result.log.HasErrorContaining("vr.xml: Patch set 'off_set' replaces the one in"));
  auto &patch_sets = result.games["vr"].patch_sets;
  Check("there are three patch sets", patch_sets.size() == 3);
  if (patch_sets.size() != 3)
    return;
  Check("a replaced patch set keeps its position, a new one is last", patch_sets[0].name == "on_set" && patch_sets[1].name == "off_set" && patch_sets[2].name == "new_set");
  const Game::PatchSet &replaced = patch_sets[1];
  Check("the replacement has the overlay's default and description", replaced.default_on && replaced.description == "Replaced");
  Check("the replacement has only the overlay's patches", replaced.patches_by_region.count("rom_main") && replaced.patches_by_region.at("rom_main").size() == 2 && replaced.patches_by_region.at("rom_main")[0].offset == 0x400);
}

static void TestOverlayOnlyChangesItsGame()
{
  std::string overlay =
    "<games>\n"
    "  <game name=\"vrext\">\n"
    "    <roms><patches>\n"
    "      <patchset name=\"clone_set\"><patch region=\"rom_main\" bits=\"8\" offset=\"0\" value=\"0\" /></patchset>\n"
    "    </patches></roms>\n"
    "  </game>\n"
    "  <game name=\"vr\">\n"
    "    <roms><patches>\n"
    "      <patchset name=\"parent_set\"><patch region=\"rom_main\" bits=\"8\" offset=\"0\" value=\"0\" /></patchset>\n"
    "    </patches></roms>\n"
    "  </game>\n"
    "</games>\n";
  LoadResult result = LoadGamesWithOverlays({
    GameXML("vr", "", s_parentFiles, s_patchSetsXML),
    GameXML("vrext", "vr", { { "vrext-epr-14882.14", "0x696B7146" } })
  }, { { "vrext", overlay } });
  Check("the clone has the overlay's patch set", result.games["vrext"].patch_sets.size() == 1 && FindPatchSet(result, "vrext", "clone_set"));
  Check("the parent is not changed", result.games["vr"].patch_sets.size() == 2 && !FindPatchSet(result, "vr", "parent_set"));
  Check("the other game in the overlay is reported", result.log.HasErrorContaining("vrext.xml: Ignoring game 'vr'. An overlay for 'vr' must be named 'vr.xml'."));
}

static void TestOverlayErrors()
{
  LoadResult result = LoadGamesWithOverlays({
    GameXML("vr", "", s_parentFiles, s_patchSetsXML),
    GameXML("vf", "", { { "epr-14882.14", "0x696B7146" }, { "epr-14883.15", "0x02F8B3AF" } })
  }, {
    { "vr", "<games><game name=\"vr\">\n" },
    { "vf", OverlayXML("vf",
      "        <patchset name=\"vf_set\">\n"
      "          <patch region=\"nope\" bits=\"8\" offset=\"0\" value=\"0\" />\n"
      "          <patch region=\"rom_main\" bits=\"8\" offset=\"0\" value=\"0\" />\n"
      "        </patchset>\n") } });
  Check("errors in overlays are not errors of the definitions", !result.xml_errors && result.num_games == 2);
  Check("a file that cannot be parsed is reported", result.log.HasErrorContaining("vr.xml"));
  Check("a game whose overlay cannot be parsed is not changed", result.games["vr"].patch_sets.size() == 2);
  Check("a patch to an undefined region is reported with the overlay", result.log.HasErrorContaining("vf.xml: Ignoring ROM patch in patch set 'vf_set' for undefined region 'nope'"));
  const Game::PatchSet *vf_set = FindPatchSet(result, "vf", "vf_set");
  Check("only the patch to a defined region is kept", vf_set && vf_set->patches_by_region.size() == 1 && vf_set->patches_by_region.count("rom_main"));
}

static void TestNoOverlays()
{
  LoadResult none = LoadGames({ GameXML("vr", "", s_parentFiles, s_patchSetsXML) }, "");
  Check("with no directory, the definitions load without errors", !none.xml_errors && none.log.errors.empty());
  Check("with no directory, the patch sets are not changed", none.games["vr"].patch_sets.size() == 2);
  std::string missing = (std::filesystem::temp_directory_path() / "Supermodel_Test_GamesXML_Missing").string();
  LoadResult absent = LoadGames({ GameXML("vr", "", s_parentFiles, s_patchSetsXML) }, missing);
  Check("with a missing directory, the definitions load without errors", !absent.xml_errors && absent.log.errors.empty());
  Check("with a missing directory, the patch sets are not changed", absent.games["vr"].patch_sets.size() == 2);
}

int main(int argc, char **argv)
{
  if (argc > 1)
    s_gamesXMLFile = argv[1];

  Test("Games.xml loads without errors", TestGamesXMLLoads);
  Test("Clone with unique file names", TestUniqueNames);
  Test("Clone shares an identical file with its parent", TestCloneSharesParentFile);
  Test("Clone uses a parent's file name for another file", TestCloneReusesParentName);
  Test("Two clones use one file name for different files", TestClonesReuseOneName);
  Test("Unrelated games use one file name", TestUnrelatedGamesShareName);
  Test("Games.xml patch sets", TestGamesXMLPatchSets);
  Test("Patch sets are read", TestPatchSets);
  Test("Invalid patch sets are reported", TestInvalidPatchSets);
  Test("Clone does not inherit patch sets", TestCloneDoesNotInheritPatchSets);
  Test("Patches setting selects patch sets", TestResolvePatchSets);
  Test("Patch sets are added to the ROM regions", TestApplyPatchSets);
  Test("Expected values select the patch sets", TestExpectedValues);
  Test("Overlays add and replace patch sets", TestOverlayPatchSets);
  Test("Overlay changes only its game", TestOverlayOnlyChangesItsGame);
  Test("Errors in overlays are reported", TestOverlayErrors);
  Test("No overlays", TestNoOverlays);

  printf("%s: %d failed checks\n", s_failures == 0 ? "ALL PASSED" : "FAILED", s_failures);
  return s_failures == 0 ? 0 : 1;
}
