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
 * check that GameLoader still detects that case.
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
#include <memory>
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
  CErrorCollector log;
};

static LoadResult LoadXMLFile(const std::string &filename)
{
  LoadResult result;
  auto collector = std::make_shared<CErrorCollector>();
  SetLogger(collector);
  GameLoader loader(filename);
  SetLogger(nullptr);
  result.xml_errors = loader.HasXMLErrors();
  result.num_games = loader.GetGames().size();
  result.log = *collector;
  return result;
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

/******************************************************************************
 File names in a parent/clone family
******************************************************************************/

struct ROMFile
{
  const char *name;
  const char *crc32;
};

// A Model 1 game with one region, as in Games.xml
static std::string GameXML(const std::string &name, const std::string &parent, const std::vector<ROMFile> &files)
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
static LoadResult LoadGames(const std::vector<std::string> &games)
{
  std::filesystem::path path = std::filesystem::temp_directory_path() / "Supermodel_Test_GamesXML.xml";
  {
    std::ofstream file(path);
    file << "<games>\n";
    for (auto &game: games)
      file << game;
    file << "</games>\n";
  }
  LoadResult result = LoadXMLFile(path.string());
  std::error_code ec;
  std::filesystem::remove(path, ec);
  return result;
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

  printf("%s: %d failed checks\n", s_failures == 0 ? "ALL PASSED" : "FAILED", s_failures);
  return s_failures == 0 ? 0 : 1;
}
