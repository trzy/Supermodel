/**
 ** Supermodel
 ** A Sega Model Series Arcade Emulator.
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

#ifndef INCLUDED_GAMELOADER_H
#define INCLUDED_GAMELOADER_H

#include "Util/NewConfig.h"
#include "Pkgs/unzip.h"
#include "Game.h"
#include "ROMSet.h"
#include <map>
#include <set>

class GameLoader
{
private:
  // Describes a file node in the game XML
  struct File
  {
    typedef std::shared_ptr<File> ptr_t;
    std::string filename;
    uint32_t offset = 0;
    uint32_t size = 0;
    uint32_t crc32 = 0;
    bool has_crc32 = false;
    static ptr_t Create(const GameLoader &loader, const Util::Config::Node &file_node);
    bool Matches(const std::string &filename, uint32_t crc32) const;
    bool operator==(const File &rhs) const;
  };

  // Describes a region node in the game XML
  struct Region
  {
    typedef std::shared_ptr<Region> ptr_t;
    std::string region_name;
    uint32_t stride = 0;
    uint32_t chunk_size = 0;
    std::string byte_layout;
    bool required = false;
    bool merge = true;    // in a child set: merged with the parent's region (else replaces it; with no files, removes it)
    std::vector<File::ptr_t> files;
    static ptr_t Create(const GameLoader &loader, const Util::Config::Node &region_node);
    bool AttribsMatch(const ptr_t &other) const;
    bool FindFileIndexByOffset(size_t *idx, uint32_t offset) const;
  };

  // Game information from XML
  std::map<std::string, Game> m_game_info_by_game;
  std::map<std::string, size_t> m_game_order;   // position in the XML file (the first listed is preferred)

  // ROM patches by game and by region. Cannot place into Region because child
  // sets do not inherit parent patches, which may complicate merging.
  typedef std::map<std::string, std::vector<ROM::BigEndianPatch>> PatchesByRegion_t;
  std::map<std::string, PatchesByRegion_t> m_patches_by_game;

  // Parsed XML
  typedef std::map<std::string, Region::ptr_t> RegionsByName_t;
  std::map<std::string, RegionsByName_t> m_regions_by_game;         // all games as defined in XML
  std::map<std::string, RegionsByName_t> m_regions_by_merged_game;  // only child sets merged w/ parents
  std::string m_xml_filename;         // the file that is being parsed: Games.xml or an overlay
  std::string m_base_xml_filename;    // Games.xml
  std::string m_overlay_directory;
  std::set<std::string> m_games_with_overlays;  // games whose overlay file exists

  // Single compressed file inside of a zip archive
  struct ZippedFile
  {
    unzFile zf = nullptr;
    std::string zipfilename;  // zip archive
    std::string filename;     // file inside the zip archive
    uint32_t uncompressed_size = 0;
    uint32_t crc32 = 0;
  };

  // Multiple zip archives
  struct ZipArchive
  {
    std::vector<std::string> zipfilenames;
    std::vector<unzFile> zfs;
    std::map<uint32_t, ZippedFile> files_by_crc;

    ~ZipArchive()
    {
      for (auto &zf: zfs)
      {
        unzClose(zf);
      }
    }
  };

  bool LoadZipArchive(ZipArchive *zip, const std::string &zipfilename) const;
  const ZippedFile *LookupFile(const File::ptr_t &file, const ZipArchive &zip) const;
  bool FileExistsInZipArchive(const File::ptr_t &file, const ZipArchive &zip) const;
  bool LoadZippedFile(std::shared_ptr<uint8_t> *buffer, uint32_t *file_size, const GameLoader::File::ptr_t &file, const ZipArchive &zip) const;
  static bool MissingAttrib(const GameLoader &loader, const Util::Config::Node &node, const std::string &attribute);
  bool ParsePatch(PatchesByRegion_t *patches_by_region, const Util::Config::Node &patch_node, const std::string &game_name) const;
  bool ParsePatchSet(Game::PatchSet *patch_set, const Util::Config::Node &patchset_node, const std::string &game_name) const;
  bool LoadGamesFromXML(const Util::Config::Node &xml);
  const RegionsByName_t &GetRegions(const Game &game) const;
  std::string GetOverlayFilename(const std::string &game_name) const;
  void LoadOverlays();
  void LoadOverlay(Game *game, const std::string &filename);
  bool MergeChildrenWithParents();
  bool CheckFileNamesInFamilies() const;
  void LogROMDefinition(const std::string &game_name, const RegionsByName_t &regions_by_name) const;
  bool ParseXML(const Util::Config::Node &xml);
  bool LoadDefinitionXML(const std::string &filename);
  static void FindEquivalentFiles(std::set<File::ptr_t> *equivalent_files, const std::set<File::ptr_t> &a, const std::set<File::ptr_t> &b);
  void IdentifyGamesInZipArchive(
    std::set<std::string> *complete_games,
    std::map<std::string, std::set<File::ptr_t>> *files_missing_by_game,
    const ZipArchive &zip,
    const std::map<std::string, RegionsByName_t> &regions_by_game) const;
  bool ComputeRegionSize(uint32_t *region_size, const Region::ptr_t &region, const ZipArchive &zip) const;
  void ChooseGameInZipArchive(std::string *chosen_game, bool *missing_parent_roms, const ZipArchive &zip, const std::string &zipfilename) const;
  bool LoadRegion(ROM *buffer, const GameLoader::Region::ptr_t &region, const ZipArchive &zip) const;
  bool LoadROMs(ROMSet *rom_set, const std::string &game_name, const ZipArchive &zip) const;
  void LoadDeviceROMs(ROMSet *rom_set, const Game &game, const std::string &rom_dir, const ZipArchive &game_zip) const;

  bool m_xml_error = false;

public:
  // A file in a ROM set, for tools such as ROM auditors (DAT files)
  struct ROMSetFile
  {
    std::string name;
    uint32_t size = 0;
    uint32_t crc32 = 0;
    bool has_crc32 = false;
  };

  // A ROM set with all of its files. A clone's files include the files that it
  // uses from its parent.
  struct ROMSetFiles
  {
    const Game *game = nullptr;
    std::vector<ROMSetFile> files;
  };

  // overlay_directory holds overlays: files named <game>.xml, in the format of
  // xml_file, that add ROM patches and patch sets to that game. A patch set
  // in an overlay replaces the patch set with the same name. If
  // overlay_directory is empty, no overlays are loaded.
  GameLoader(const std::string &xml_file, const std::string &overlay_directory = "");
  bool Load(Game *game, ROMSet *rom_set, const std::string &zipfilename) const;
  const std::map<std::string, Game> &GetGames() const
  {
    return m_game_info_by_game;
  }

  // Returns the ROM sets in the order of the XML file
  std::vector<ROMSetFiles> GetROMSetFiles() const;

  // Returns the names of the game's active patch sets. changes is the
  // "Patches" setting: a list of changes to the defaults, separated by commas.
  // "+name" or "name" turns a patch set on and "-name" turns it off. A later
  // change to the same patch set overrides an earlier one. With log_errors,
  // unknown names are logged.
  static std::set<std::string> ResolvePatchSets(const Game &game, const std::string &changes, bool log_errors);

  // Returns the "Patches" setting that makes the given patch sets active: only
  // the differences from the defaults, empty if there are none.
  static std::string PatchSetChanges(const Game &game, const std::set<std::string> &active);

  // Adds the patches of the active patch sets to the ROM regions and logs the
  // active patch sets.
  static void ApplyPatchSets(ROMSet *rom_set, const Game &game, const std::string &changes);

  // True if the XML file could not be loaded or has errors
  bool HasXMLErrors() const
  {
    return m_xml_error;
  }
};

#endif  // INCLUDED_GAMELOADER_H
