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

#include "GameLoader.h"
#include "OSD/Logger.h"
#include "Util/NewConfig.h"
#include "Util/ConfigBuilders.h"
#include "Util/ByteSwap.h"
#include "Util/Format.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <utility>

bool GameLoader::LoadZipArchive(ZipArchive *zip, const std::string &zipfilename) const
{
  unzFile zf = unzOpen(zipfilename.c_str());
  if (NULL == zf)
  {
    ErrorLog("Could not open '%s'.", zipfilename.c_str());
    return true;
  }
  zip->zipfilenames.push_back(zipfilename);
  zip->zfs.push_back(zf);

  // Identify all files in zip archive
  int err;
  for (err = unzGoToFirstFile(zf); err == UNZ_OK; err = unzGoToNextFile(zf))
  {
    unz_file_info file_info;
    char filename_buffer[256];
    if (UNZ_OK != unzGetCurrentFileInfo(zf, &file_info, filename_buffer, sizeof(filename_buffer), NULL, 0, NULL, 0))
      continue;
    zip->files_by_crc[file_info.crc].zf = zf;
    zip->files_by_crc[file_info.crc].zipfilename = zipfilename;
    zip->files_by_crc[file_info.crc].filename = filename_buffer;
    zip->files_by_crc[file_info.crc].uncompressed_size = file_info.uncompressed_size;
    zip->files_by_crc[file_info.crc].crc32 = file_info.crc;
  }

  if (err != UNZ_END_OF_LIST_OF_FILE)
  {
    ErrorLog("Unable to read the contents of '%s' (code 0x%x).", zipfilename.c_str(), err);
    return true;
  }
  InfoLog("Opened %s.", zipfilename.c_str());
  return false;
}

bool GameLoader::FileExistsInZipArchive(const File::ptr_t &file, const ZipArchive &zip) const
{
  if (file->has_crc32)
  {
    auto it = zip.files_by_crc.find(file->crc32);
    return it != zip.files_by_crc.end();
  }

  // Try to lookup by name
  for (auto &v: zip.files_by_crc)
  {
    if (Util::ToLower(v.second.filename) == file->filename)
      return true;
  }
  return false;
}

const GameLoader::ZippedFile *GameLoader::LookupFile(const File::ptr_t &file, const ZipArchive &zip) const
{
  if (file->has_crc32)
  {
    auto it = zip.files_by_crc.find(file->crc32);
    if (it == zip.files_by_crc.end())
    {
      if (zip.zfs.size() == 1)
        ErrorLog("'%s' with CRC32 0x%08x not found in '%s'.", file->filename.c_str(), file->crc32, zip.zipfilenames[0].c_str());
      else
        ErrorLog("'%s' with CRC32 0x%08x not found in '%s'.", file->filename.c_str(), file->crc32, Util::Format("', '").Join(zip.zipfilenames).str().c_str());
      return nullptr;
    }
    return &it->second;
  }

  // Try to lookup by name
  for (auto &v: zip.files_by_crc)
  {
    if (Util::ToLower(v.second.filename) == file->filename)
      return &v.second;
  }
  if (zip.zfs.size() == 1)
    ErrorLog("'%s' not found in '%s'.", file->filename.c_str(), zip.zipfilenames[0].c_str());
  else
    ErrorLog("'%s' not found in '%s'.", file->filename.c_str(), Util::Format("', '").Join(zip.zipfilenames).str().c_str());
  return nullptr;
}

bool GameLoader::LoadZippedFile(std::shared_ptr<uint8_t> *buffer, uint32_t *file_size, const GameLoader::File::ptr_t &file, const ZipArchive &zip) const
{
  // Locate file
  const ZippedFile *zipped_file = LookupFile(file, zip);
  if (!zipped_file)
    return true;
  if (UNZ_OK != unzLocateFile(zipped_file->zf, zipped_file->filename.c_str(), 2))
  {
    ErrorLog("Unable to locate '%s' in '%s'. Is zip file corrupt?", zipped_file->filename.c_str(), zipped_file->zipfilename.c_str());
    return true;
  }

  // Read it in
  if (UNZ_OK != unzOpenCurrentFile(zipped_file->zf))
  {
    ErrorLog("Unable to read '%s' from '%s'. Is zip file corrupt?", zipped_file->filename.c_str(), zipped_file->zipfilename.c_str());
    return true;
  }
  *file_size = zipped_file->uncompressed_size;
  buffer->reset(new uint8_t[*file_size], std::default_delete<uint8_t[]>());
  auto bytes_read = unzReadCurrentFile(zipped_file->zf, buffer->get(), *file_size);
  if (bytes_read != *file_size)
  {
    ErrorLog("Unable to read '%s' from '%s'. Is zip file corrupt?", zipped_file->filename.c_str(), zipped_file->zipfilename.c_str());
    unzCloseCurrentFile(zipped_file->zf);
    return true;
  }

  // And close it
  if (UNZ_CRCERROR == unzCloseCurrentFile(zipped_file->zf))
    ErrorLog("CRC error reading '%s' from '%s'. File may be corrupt.", zipped_file->filename.c_str(), zipped_file->zipfilename.c_str());
  return false;
}

bool GameLoader::MissingAttrib(const GameLoader &loader, const Util::Config::Node &node, const std::string &attribute)
{
  if (node[attribute].Empty())
  {
    ErrorLog("%s: <%s> tag is missing required attribute '%s'.", loader.m_xml_filename.c_str(), node.Key().c_str(), attribute.c_str());
    return true;
  }
  return false;
}

GameLoader::File::ptr_t GameLoader::File::Create(const GameLoader &loader, const Util::Config::Node &file_node)
{
  // Evaluate separately (not in a single expression) to avoid short-circuit evaluation,
  // ensuring all missing attributes are detected and reported.
  bool missingName = GameLoader::MissingAttrib(loader, file_node, "name");
  bool missingOffset = GameLoader::MissingAttrib(loader, file_node, "offset");
  bool missingSize = GameLoader::MissingAttrib(loader, file_node, "size");  // ROM auditing tools (DAT files) need it
  if (missingName || missingOffset || missingSize)
    return ptr_t();
  ptr_t file = std::make_shared<File>();
  file->offset = file_node["offset"].ValueAs<uint32_t>();
  file->size = file_node["size"].ValueAs<uint32_t>();
  file->filename = Util::ToLower(file_node["name"].ValueAs<std::string>());
  file->has_crc32 = file_node["crc32"].Exists();
  file->crc32 = file->has_crc32 ? file_node["crc32"].ValueAs<uint32_t>() : 0;
  return file;
}

bool GameLoader::File::Matches(const std::string &filename_to_match, uint32_t crc32_to_match) const
{
  if (has_crc32)
    return crc32_to_match == crc32;
  return Util::ToLower(filename_to_match) == filename;
}

bool GameLoader::File::operator==(const File &rhs) const
{
  return Matches(rhs.filename, rhs.crc32);
}

GameLoader::Region::ptr_t GameLoader::Region::Create(const GameLoader &loader, const Util::Config::Node &region_node)
{
  // Evaluate separately (not in a single expression) to avoid short-circuit evaluation,
  // ensuring all missing attributes are detected and reported.
  bool missingName = GameLoader::MissingAttrib(loader, region_node, "name");
  bool missingStride = MissingAttrib(loader, region_node, "stride");
  bool missingChunkSize = GameLoader::MissingAttrib(loader, region_node, "chunk_size");
  if (missingName || missingStride || missingChunkSize)
    return ptr_t();

  if (region_node["byte_swap"].Exists() && region_node["byte_layout"].Exists())
  {
    ErrorLog("%s: '%s' region has both 'byte_swap' and 'byte_layout' attributes. Use one or the other.", loader.m_xml_filename.c_str(), region_node["name"].Value<std::string>().c_str());
    return ptr_t();
  }

  ptr_t region = std::make_shared<Region>();

  region->region_name = region_node["name"].Value<std::string>();

  region->stride = region_node["stride"].ValueAs<uint32_t>();
  if (region->stride == 0)
  {
    ErrorLog("%s: '%s' stride length must be greater than 0.", loader.m_xml_filename.c_str(), region->region_name.c_str());
    return ptr_t();
  }

  region->chunk_size = region_node["chunk_size"].ValueAs<uint32_t>();
  if (region->chunk_size == 0)
  {
    ErrorLog("%s: '%s' chunk size must be greater than 0.", loader.m_xml_filename.c_str(), region->region_name.c_str());
    return ptr_t();
  }

  region->required = region_node["required"].ValueAsDefault<bool>(true);
  region->merge = region_node["merge"].ValueAsDefault<bool>(true);

  // Byte layout. If byte_swap was specified, construct the byte swapped layout string based on
  // stride size. If byte_swap is set to false, empty layout string is fine.
  if (region_node["byte_swap"].Exists())
  {
    if (region_node["byte_swap"].ValueAs<bool>())
    {
      // Special case: if chunk size and stride are both 1, change them both to 2 so we can allow byte
      // swapping (these values are used for singular ROMs that don't need to be merged; technically,
      // the stride and chunk size should be 2 since they are 16-bit ROMs).
      if (region->stride == 1 && region->chunk_size == 1)
      {
        region->stride = 2;
        region->chunk_size = 2;
      }

      std::string byte_layout;
      for (uint32_t i = 0; i < region->stride; i++)
      {
        byte_layout += '0' + char(i ^ 1);
      }
      region->byte_layout = byte_layout;
    }
  }
  else
  {
    region->byte_layout = region_node["byte_layout"].ValueAsDefault<std::string>(std::string());

  }

  return region;
}

bool GameLoader::Region::AttribsMatch(const ptr_t &other) const
{
  return stride == other->stride && chunk_size == other->chunk_size && byte_layout == other->byte_layout;
}

bool GameLoader::Region::FindFileIndexByOffset(size_t *idx, uint32_t offset) const
{
  for (size_t i = 0; i < files.size(); i++)
  {
    if (files[i]->offset == offset)
    {
      *idx = i;
      return true;
    }
  }
  return false;
}

// Returns false if the game is not valid (prints the error)
static bool PopulateGameInfo(Game *game, const Util::Config::Node &game_node)
{
  game->name = game_node["name"].ValueAs<std::string>();
  game->parent = game_node["parent"].ValueAsDefault<std::string>("");
  game->title = game_node["identity/title"].ValueAsDefault<std::string>("Unknown");
  game->version = game_node["identity/version"].ValueAsDefault<std::string>("");
  game->manufacturer = game_node["identity/manufacturer"].ValueAsDefault<std::string>("Unknown");
  game->year = game_node["identity/year"].ValueAsDefault<unsigned>(0);
  game->polygon_memory = game_node["hardware/polygon_memory"].ValueAsDefault<unsigned>(0);
  std::map<std::string, Game::Platform> platforms
  {
    { "",                 Game::PLATFORM_MODEL3 },  // default to Model 3
    { "Sega Model 3",     Game::PLATFORM_MODEL3 },
    { "Real3D PRO-1000",  Game::PLATFORM_PRO1000 },
    { "Sega Model 1",     Game::PLATFORM_MODEL1 },
    { "Sega Model 2",     Game::PLATFORM_MODEL2 },
    { "Sega System 32",   Game::PLATFORM_SYSTEM32 },
    { "Namco System 22",  Game::PLATFORM_NAMCOSYSTEM22 },
    { "Namco System 21",  Game::PLATFORM_NAMCOSYSTEM21 },
    { "Namco System 23",  Game::PLATFORM_NAMCOSYSTEM23 }
  };
  std::string platform = game_node["hardware/platform"].ValueAsDefault<std::string>("");
  if (platforms.find(platform) == platforms.end())
    ErrorLog("Unknown platform '%s' for '%s'. Defaulting to Sega Model 3.", platform.c_str(), game->name.c_str());
  game->platform = platforms[platform];
  // The stepping must be a stepping of the platform. The PRO-1000 default is
  // the PRO-1100 and the Model 2 default is the Model 2A.
  std::map<std::string, Game::Stepping> model3_steppings
  {
    { "1.0",  Game::Stepping::MODEL3_1_0 },
    { "1.5",  Game::Stepping::MODEL3_1_5 },
    { "2.0",  Game::Stepping::MODEL3_2_0 },
    { "2.1",  Game::Stepping::MODEL3_2_1 }
  };
  std::map<std::string, Game::Stepping> pro1000_steppings
  {
    { "",     Game::Stepping::PRO1000_1100 },
    { "1100", Game::Stepping::PRO1000_1100 },
    { "1200", Game::Stepping::PRO1000_1200 },
    { "1400", Game::Stepping::PRO1000_1400 }
  };
  std::map<std::string, Game::Stepping> model1_steppings
  {
    { "",     Game::Stepping::MODEL1 }
  };
  std::map<std::string, Game::Stepping> system32_steppings
  {
    { "",         Game::Stepping::SYSTEM32 },
    { "Multi 32", Game::Stepping::SYSTEM32_MULTI }
  };
  std::map<std::string, Game::Stepping> namcosystem22_steppings
  {
    { "",         Game::Stepping::NAMCOSYSTEM22 },
    { "Super 22", Game::Stepping::NAMCOSYSTEM22_SUPER }
  };
  std::map<std::string, Game::Stepping> namcosystem21_steppings
  {
    { "",         Game::Stepping::NAMCOSYSTEM21_C67 },
    { "Winning Run", Game::Stepping::NAMCOSYSTEM21_WINRUN }
  };
  std::map<std::string, Game::Stepping> namcosystem23_steppings
  {
    { "",         Game::Stepping::NAMCOSYSTEM23 },
    { "22.5",     Game::Stepping::NAMCOSYSTEM22_5 },
    { "Super 23", Game::Stepping::NAMCOSYSTEM23_SUPER },
    { "Super 23 Evo2", Game::Stepping::NAMCOSYSTEM23_EVO2 }
  };
  std::map<std::string, Game::Stepping> model2_steppings
  {
    { "",     Game::Stepping::MODEL2A },
    { "2",    Game::Stepping::MODEL2 },
    { "2A",   Game::Stepping::MODEL2A },
    { "2B",   Game::Stepping::MODEL2B },
    { "2C",   Game::Stepping::MODEL2C }
  };
  bool pro1000 = game->platform == Game::PLATFORM_PRO1000;
  bool model1 = game->platform == Game::PLATFORM_MODEL1;
  bool model2 = game->platform == Game::PLATFORM_MODEL2;
  bool system32 = game->platform == Game::PLATFORM_SYSTEM32;
  bool namcosystem22 = game->platform == Game::PLATFORM_NAMCOSYSTEM22;
  bool namcosystem21 = game->platform == Game::PLATFORM_NAMCOSYSTEM21;
  bool namcosystem23 = game->platform == Game::PLATFORM_NAMCOSYSTEM23;
  const auto &steppings = namcosystem23 ? namcosystem23_steppings : namcosystem21 ? namcosystem21_steppings : namcosystem22 ? namcosystem22_steppings : system32 ? system32_steppings : model2 ? model2_steppings : model1 ? model1_steppings : pro1000 ? pro1000_steppings : model3_steppings;
  std::string stepping = game_node["hardware/stepping"].ValueAsDefault<std::string>("");
  auto stepping_it = steppings.find(stepping);
  if (stepping_it == steppings.end())
  {
    ErrorLog("Stepping '%s' of '%s' is not a %s stepping (%s). Ignoring this game.", stepping.c_str(), game->name.c_str(),
             namcosystem23 ? "Namco System 23" : namcosystem21 ? "Namco System 21" : namcosystem22 ? "Namco System 22" : system32 ? "Sega System 32" : model2 ? "Sega Model 2" : model1 ? "Sega Model 1" : pro1000 ? "Real3D PRO-1000" : "Sega Model 3",
             model1 ? "none" : namcosystem23 ? "none, 22.5, Super 23, or Super 23 Evo2" : namcosystem21 ? "none or Winning Run" : namcosystem22 ? "none or Super 22" : system32 ? "none or Multi 32" : model2 ? "2, 2A, 2B, or 2C" : pro1000 ? "1100, 1200, or 1400" : "1.0, 1.5, 2.0, or 2.1");
    return false;
  }
  game->stepping = stepping_it->second;
  std::map<std::string, Game::MpegBoardType> mpeg_board_types
  {
    { "",     Game::MPEG_BOARD_NONE },
    { "DSB1", Game::MPEG_BOARD_DSB1 },
    { "DSB2", Game::MPEG_BOARD_DSB2 }
  };
  std::string mpeg_board_type = game_node["hardware/mpeg_board"].ValueAsDefault<std::string>("");
  if (mpeg_board_types.find(mpeg_board_type) == mpeg_board_types.end())
    ErrorLog("Unknown MPEG board type '%s' for '%s'. Only 'DSB1' and 'DSB2' are supported.", mpeg_board_type.c_str(), game->name.c_str());
  game->mpeg_board = mpeg_board_types[mpeg_board_type];
  std::map<std::string, Game::AudioTypes> audio_types
  {
    { "",                      Game::STEREO_LR }, // default to stereo
    { "Mono",                  Game::MONO },
    { "Stereo",                Game::STEREO_LR },
    { "StereoReversed",        Game::STEREO_RL },
    { "QuadFrontRear",         Game::QUAD_1_FLR_2_RLR },
    { "QuadFrontRearReversed", Game::QUAD_1_FRL_2_RRL },
    { "QuadRearFront",         Game::QUAD_1_RLR_2_FLR },
    { "QuadRearFrontReversed", Game::QUAD_1_RRL_2_FRL },
    { "QuadMix",               Game::QUAD_1_LR_2_FR_MIX}
  };
  std::string audio_type = game_node["hardware/audio"].ValueAsDefault<std::string>("");
  game->audio = audio_types[audio_type];
  game->encryption_key = game_node["hardware/encryption_key"].ValueAsDefault<uint32_t>(0);
  game->netboard_present = game_node["hardware/netboard"].ValueAsDefault<bool>(false);

  std::map<std::string, uint32_t> input_flags
  {
    { "common",           Game::INPUT_COMMON },
    { "vehicle",          Game::INPUT_VEHICLE },
    { "joystick1",        Game::INPUT_JOYSTICK1 },
    { "joystick2",        Game::INPUT_JOYSTICK2 },
    { "fighting",         Game::INPUT_FIGHTING },
    { "vr4",              Game::INPUT_VR4 },
    { "viewchange",       Game::INPUT_VIEWCHANGE },
    { "shift4",           Game::INPUT_SHIFT4 },
    { "shiftupdown",      Game::INPUT_SHIFTUPDOWN },
    { "handbrake",        Game::INPUT_HANDBRAKE },
    { "harley",           Game::INPUT_HARLEY },
    { "gun1",             Game::INPUT_GUN1 },
    { "gun2",             Game::INPUT_GUN2 },
    { "analog_joystick",  Game::INPUT_ANALOG_JOYSTICK },
    { "twin_joysticks",   Game::INPUT_TWIN_JOYSTICKS },
    { "soccer",           Game::INPUT_SOCCER },
    { "spikeout",         Game::INPUT_SPIKEOUT },
    { "analog_gun1",      Game::INPUT_ANALOG_GUN1 },
    { "analog_gun2",      Game::INPUT_ANALOG_GUN2 },
    { "ski",              Game::INPUT_SKI },
    { "magtruck",         Game::INPUT_MAGTRUCK },
    { "fishing",          Game::INPUT_FISHING },
    { "throttle",         Game::INPUT_THROTTLE },
    { "height_lever",     Game::INPUT_HEIGHT_LEVER },
    { "desert_tank",      Game::INPUT_DESERT_TANK },
    { "gun_pedal",        Game::INPUT_GUN_PEDAL },
    { "analog_joystick2", Game::INPUT_ANALOG_JOYSTICK2 },
    { "flight_view4",     Game::INPUT_FLIGHT_VIEW4 },
    { "vehicle2",         Game::INPUT_VEHICLE2 },
    { "vehicle2_buttons", Game::INPUT_VEHICLE2_BUTTONS },
    { "height_lever2",    Game::INPUT_HEIGHT_LEVER2 }
  };
  for (auto &node: game_node["hardware/inputs"])
  {
    if (node.Key() == "input" && node["type"].Exists())
    {
      const std::string input_type = node["type"].ValueAs<std::string>();
      game->inputs |= input_flags[input_type];
    }
  }

  std::map<std::string, Game::DriveBoardType> drive_board_types
  {
    { "Wheel",      Game::DRIVE_BOARD_WHEEL },
    { "Joystick",   Game::DRIVE_BOARD_JOYSTICK },
    { "Ski",        Game::DRIVE_BOARD_SKI },
    { "Billboard",  Game::DRIVE_BOARD_BILLBOARD},
    { "Motion",     Game::DRIVE_BOARD_MOTION}
  };
  std::string drive_board_type = game_node["hardware/drive_board"].ValueAsDefault<std::string>(std::string());
  game->driveboard_type = drive_board_types[drive_board_type];
  return true;
}

// Returns false if the patch is not valid (prints the error)
bool GameLoader::ParsePatch(PatchesByRegion_t *patches_by_region, const Util::Config::Node &patch_node, const std::string &game_name) const
{
  if (MissingAttrib(*this, patch_node, "region") ||
      MissingAttrib(*this, patch_node, "bits") ||
      MissingAttrib(*this, patch_node, "offset") ||
      MissingAttrib(*this, patch_node, "value"))
    return false;
  std::string region = patch_node["region"].ValueAs<std::string>();
  unsigned bits = patch_node["bits"].ValueAs<unsigned>();
  uint32_t offset = patch_node["offset"].ValueAs<uint32_t>();
  uint64_t value = patch_node["value"].ValueAs<uint64_t>();
  if (bits != 8 && bits != 16 && bits != 32 && bits != 64)
  {
    ErrorLog("%s: Ignoring ROM patch in '%s' with invalid bit length. Must be 8, 16, 32, or 64!", m_xml_filename.c_str(), game_name.c_str());
    return false;
  }
  ROM::BigEndianPatch patch(offset, value, bits);
  if (patch_node["expect"].Exists())
  {
    patch.has_expected = true;
    patch.expected = patch_node["expect"].ValueAs<uint64_t>();
  }
  (*patches_by_region)[region].push_back(patch);
  return true;
}

static bool IsValidPatchSetName(const std::string &name)
{
  if (name.empty())
    return false;
  for (char c: name)
  {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_')
      return false;
  }
  return true;
}

static Game::PatchSet *FindPatchSet(std::vector<Game::PatchSet> *patch_sets, const std::string &name)
{
  auto it = std::find_if(patch_sets->begin(), patch_sets->end(), [&name](const Game::PatchSet &p) { return p.name == name; });
  return it == patch_sets->end() ? nullptr : &*it;
}

// Returns false if the patch set is not valid (prints the error)
bool GameLoader::ParsePatchSet(Game::PatchSet *patch_set, const Util::Config::Node &patchset_node, const std::string &game_name) const
{
  if (MissingAttrib(*this, patchset_node, "name"))
    return false;
  patch_set->name = patchset_node["name"].ValueAs<std::string>();
  if (!IsValidPatchSetName(patch_set->name))
  {
    ErrorLog("%s: Ignoring patch set '%s' in '%s'. Names can only have letters, digits, and '_'.", m_xml_filename.c_str(), patch_set->name.c_str(), game_name.c_str());
    return false;
  }
  patch_set->description = patchset_node["description"].ValueAsDefault<std::string>("");
  std::string default_state = patchset_node["default"].ValueAsDefault<std::string>("off");
  if (default_state == "on")
    patch_set->default_on = true;
  else if (default_state != "off")
    ErrorLog("%s: Patch set '%s' in '%s' has invalid default '%s'. Must be 'on' or 'off'. Using 'off'.", m_xml_filename.c_str(), patch_set->name.c_str(), game_name.c_str(), default_state.c_str());

  for (auto &patch_node: patchset_node)
  {
    if (patch_node.Key() == "patch")
      ParsePatch(&patch_set->patches_by_region, patch_node, game_name);
  }
  if (patch_set->patches_by_region.empty())
    ErrorLog("%s: Patch set '%s' in '%s' has no patches.", m_xml_filename.c_str(), patch_set->name.c_str(), game_name.c_str());
  return true;
}

bool GameLoader::LoadGamesFromXML(const Util::Config::Node &xml)
{
  for (auto it = xml.begin(); it != xml.end(); ++it)
  {
    // Root games node
    auto &root_node = *it;
    if (root_node.Key() != "games")
      continue;
    for (auto &game_node: root_node)
    {
      // Game node
      if (game_node.Key() != "game")
        continue;
      if (game_node["name"].Empty())
      {
        //TODO: associate line numbers in config
        //ErrorLog("%s: Ignoring <game> tag with missing 'name' attribute.", m_xml_filename.c_str());
        continue;
      }
      std::string game_name = game_node["name"].ValueAs<std::string>();
      if (m_regions_by_game.find(game_name) != m_regions_by_game.end())
      {
        ErrorLog("%s: Ignoring redefinition of game '%s'.", m_xml_filename.c_str(), game_name.c_str());
        continue;
      }
      m_game_order.emplace(game_name, m_game_order.size());
      if (!PopulateGameInfo(&m_game_info_by_game[game_name], game_node))
      {
        m_game_info_by_game.erase(game_name);
        continue;
      }
      RegionsByName_t &regions_by_name = m_regions_by_game[game_name];
      PatchesByRegion_t &patches_by_region = m_patches_by_game[game_name];

      for (auto &roms_node: game_node)
      {
        if (roms_node.Key() != "roms")
          continue;

        /*
         * Regions define contiguous memory areas that individual ROM files are
         * loaded into. It is possible to have multiple region tags identifying
         * the same region. They will be aggregated. This is useful for parent
         * and child ROM sets, which each may need to define the same region,
         * with the child set loading in different files to overwrite the parent
         * set.
         */
        for (auto &region_node: roms_node)
        {
          if (region_node.Key() != "region")
            continue;

          // Look up region structure or create new one if needed
          std::string region_name = region_node["name"].Value<std::string>();
          auto it2 = regions_by_name.find(region_name);
          Region::ptr_t region = (it2 != regions_by_name.end()) ? it2->second : Region::Create(*this, region_node);
          if (!region)
            continue;

          /*
           * Files are defined by the offset they are loaded at. Normally, there
           * should be one file per offset but parent/child ROM sets will violate
           * this, and so it is allowed.
           */
          std::vector<File::ptr_t> &files = region->files;
          for (auto &file_node: region_node)
          {
            if (file_node.Key() != "file")
              continue;
            File::ptr_t file = File::Create(*this, file_node);
            if (!file)
              continue;
            files.push_back(file);
          }

          // Check to ensure that some files were defined in the region (a
          // child's unmerged region may have none: it removes the parent's)
          if (files.empty() && region->merge)
            ErrorLog("%s: No files defined in region '%s' of '%s'.", m_xml_filename.c_str(), region->region_name.c_str(), game_name.c_str());
          else
            regions_by_name[region->region_name] = region;
        }

        // ROM patches, if any
        for (auto &patches_node: roms_node)
        {
          if (patches_node.Key() != "patches")
            continue;

          // A loose <patch> is always applied, a <patchset> only when active
          for (auto &patch_node: patches_node)
          {
            if (patch_node.Key() == "patchset")
            {
              Game::PatchSet patch_set;
              std::vector<Game::PatchSet> &patch_sets = m_game_info_by_game[game_name].patch_sets;
              if (!ParsePatchSet(&patch_set, patch_node, game_name))
                continue;
              if (FindPatchSet(&patch_sets, patch_set.name))
                ErrorLog("%s: Ignoring redefinition of patch set '%s' in '%s'.", m_xml_filename.c_str(), patch_set.name.c_str(), game_name.c_str());
              else
                patch_sets.push_back(patch_set);
            }
            else
              ParsePatch(&patches_by_region, patch_node, game_name);
          }
        }
      }

      // Check to ensure that some ROM regions were defined for the game
      if (regions_by_name.empty())
        ErrorLog("%s: No ROM regions defined for '%s'.", m_xml_filename.c_str(), game_name.c_str());
    }
  }
  // Check to ensure some games were defined
  if (m_regions_by_game.empty())
  {
    ErrorLog("%s: No games defined.", m_xml_filename.c_str());
    return true;
  }
  return false;
}

static bool IsChildSet(const Game &game)
{
  return !game.parent.empty();
}

bool GameLoader::MergeChildrenWithParents()
{
  bool error = false;

  for (auto &v1: m_regions_by_game)
  {
    auto &game = m_game_info_by_game[v1.first];
    if (!IsChildSet(game))  // we want child sets
      continue;

    auto &child_regions = v1.second;
    auto &parent_regions = m_regions_by_game[game.parent];

    // Rebuild child regions by copying over all parent regions first, then
    // merge in files from equivalent child regions
    RegionsByName_t new_regions;
    for (auto &v2: parent_regions)
    {
      auto &region_name = v2.first;

      // A child region with merge="false" replaces the parent's region
      // entirely (as in a non-merged ROM set, which has only the child's own
      // files), or removes it if it has no files
      auto child_it = child_regions.find(region_name);
      if (child_it != child_regions.end() && !child_it->second->merge)
      {
        if (!child_it->second->files.empty())
          new_regions[region_name] = child_it->second;
        continue;
      }

      // Copy over parent region (shallow copy is sufficient, vector of files
      // will be copied over correctly)
      new_regions[region_name] = std::make_shared<Region>(*v2.second);
      auto &new_region = new_regions[region_name];

      // Replace equivalent files from child in parent region, appending any
      // new ones
      if (child_regions.find(region_name) != child_regions.end())
      {
        auto &child_region = child_regions[region_name];
        if (!new_region->AttribsMatch(child_region))
        {
          ErrorLog("%s: Attributes of region '%s' in parent '%s' and child '%s' do not match.", m_xml_filename.c_str(), region_name.c_str(), game.parent.c_str(), game.name.c_str());
          error = true;
        }
        for (size_t i = 0; i < child_region->files.size(); i++)
        {
          size_t idx;
          if (new_region->FindFileIndexByOffset(&idx, child_region->files[i]->offset))
            new_region->files[idx] = child_region->files[i];
          else
            new_region->files.push_back(child_region->files[i]);
        }
      }
    }

    // Simply append any region in child that does *not* exist in parent
    for (auto &v2: child_regions)
    {
      if (new_regions.find(v2.first) == new_regions.end() && !v2.second->files.empty())
      {
        // Since these are pointers anyway, just insert directly
        new_regions[v2.first] = v2.second;
      }
    }

    // Save the final result
    m_regions_by_merged_game[v1.first] = new_regions;
  }

  return error;
}

// A merged ROM set keeps a parent and its clones in one zip file. Thus, a file
// name must identify one file in all of the family.
bool GameLoader::CheckFileNamesInFamilies() const
{
  bool error = false;
  // Parent name -> file name -> first game and file with that name
  std::map<std::string, std::map<std::string, std::pair<std::string, File::ptr_t>>> files_by_family;
  for (auto &v1: m_regions_by_game)
  {
    const std::string &game_name = v1.first;
    auto game_it = m_game_info_by_game.find(game_name);
    if (game_it == m_game_info_by_game.end())
      continue;
    const Game &game = game_it->second;
    auto &files_by_name = files_by_family[IsChildSet(game) ? game.parent : game_name];
    for (auto &v2: v1.second)
    {
      for (auto &file: v2.second->files)
      {
        auto it = files_by_name.find(file->filename);
        if (it == files_by_name.end())
          files_by_name[file->filename] = { game_name, file };
        else if (!(*it->second.second == *file))
        {
          ErrorLog("%s: File '%s' in '%s' and file '%s' in '%s' are different but have the same name. File names must be unique in a parent/clone family.", m_xml_filename.c_str(), file->filename.c_str(), game_name.c_str(), it->second.second->filename.c_str(), it->second.first.c_str());
          error = true;
        }
      }
    }
  }
  return error;
}

void GameLoader::LogROMDefinition(const std::string &game_name, const RegionsByName_t &regions_by_name) const
{
  InfoLog("%s:", game_name.c_str());
  for (auto &v2: regions_by_name)
  {
    InfoLog("  %s: stride=%zu, chunk size=%zu, byte layout=%s", v2.first.c_str(), v2.second->stride, v2.second->chunk_size, v2.second->byte_layout.c_str());
    for (auto &file: v2.second->files)
    {
      InfoLog("    %s, crc32=0x%08x, offset=0x%08x", file->filename.c_str(), file->crc32, file->offset);
    }
  }
}

bool GameLoader::ParseXML(const Util::Config::Node &xml)
{
  if (LoadGamesFromXML(xml))
    return true;

  // More than one level of parents not allowed
  bool error = false;
  std::set<std::string> parents_with_parents;
  for (auto &v: m_game_info_by_game)
  {
    if (IsChildSet(v.second))
    {
      if (IsChildSet(m_game_info_by_game[v.second.parent]))
      {
        parents_with_parents.insert(v.second.parent);
        error = true;
      }
    }
  }
  for (auto &game_name: parents_with_parents)
  {
    ErrorLog("%s: Parent ROM set '%s' also has parent defined, which is not allowed.", m_xml_filename.c_str(), game_name.c_str());
  }

  error |= CheckFileNamesInFamilies();

  if (MergeChildrenWithParents())
    return true;

  // Errors in overlays only cause their contents to be ignored
  LoadOverlays();
  return error;
}

const GameLoader::RegionsByName_t &GameLoader::GetRegions(const Game &game) const
{
  return IsChildSet(game) ? m_regions_by_merged_game.find(game.name)->second : m_regions_by_game.find(game.name)->second;
}

std::string GameLoader::GetOverlayFilename(const std::string &game_name) const
{
  return (std::filesystem::path(m_overlay_directory) / (game_name + ".xml")).make_preferred().string();
}

void GameLoader::LoadOverlays()
{
  if (m_overlay_directory.empty())
    return;
  for (auto &v: m_game_info_by_game)
  {
    std::string filename = GetOverlayFilename(v.first);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(filename, ec))
      continue;
    m_games_with_overlays.insert(v.first);
    m_xml_filename = filename;  // error messages name the overlay
    LoadOverlay(&v.second, filename);
  }
  m_xml_filename = m_base_xml_filename;
}

void GameLoader::LoadOverlay(Game *game, const std::string &filename)
{
  Util::Config::Node xml("xml");
  if (Util::Config::FromXMLFile(&xml, filename))
    return;

  bool found = false;
  bool found_other_game = false;  // already reported
  PatchesByRegion_t patches_by_region;
  std::vector<Game::PatchSet> patch_sets;
  for (auto &root_node: xml)
  {
    if (root_node.Key() != "games")
      continue;
    for (auto &game_node: root_node)
    {
      if (game_node.Key() != "game")
        continue;
      std::string game_name = game_node["name"].ValueAsDefault<std::string>("");
      if (game_name.empty())
        continue;
      if (game_name != game->name)
      {
        ErrorLog("%s: Ignoring game '%s'. An overlay for '%s' must be named '%s.xml'.", filename.c_str(), game_name.c_str(), game_name.c_str(), game_name.c_str());
        found_other_game = true;
        continue;
      }
      if (found)
      {
        ErrorLog("%s: Ignoring redefinition of game '%s'.", filename.c_str(), game_name.c_str());
        continue;
      }
      found = true;

      // Only patches are taken from an overlay
      for (auto &roms_node: game_node)
      {
        if (roms_node.Key() != "roms")
          continue;
        for (auto &patches_node: roms_node)
        {
          if (patches_node.Key() != "patches")
            continue;
          for (auto &patch_node: patches_node)
          {
            if (patch_node.Key() == "patchset")
            {
              Game::PatchSet patch_set;
              if (!ParsePatchSet(&patch_set, patch_node, game->name))
                continue;
              if (FindPatchSet(&patch_sets, patch_set.name))
                ErrorLog("%s: Ignoring redefinition of patch set '%s' in '%s'.", filename.c_str(), patch_set.name.c_str(), game->name.c_str());
              else
                patch_sets.push_back(patch_set);
            }
            else
              ParsePatch(&patches_by_region, patch_node, game->name);
          }
        }
      }
    }
  }
  if (!found)
  {
    if (!found_other_game)
      ErrorLog("%s: No definition of game '%s'.", filename.c_str(), game->name.c_str());
    return;
  }

  // Patches to undefined regions are reported here, with the name of the overlay
  const RegionsByName_t &regions_by_name = GetRegions(*game);
  for (auto it = patches_by_region.begin(); it != patches_by_region.end(); )
  {
    if (regions_by_name.find(it->first) == regions_by_name.end())
    {
      ErrorLog("%s: Ignoring ROM patch for undefined region '%s' in '%s'.", filename.c_str(), it->first.c_str(), game->name.c_str());
      it = patches_by_region.erase(it);
    }
    else
      ++it;
  }
  for (auto &patch_set: patch_sets)
  {
    for (auto it = patch_set.patches_by_region.begin(); it != patch_set.patches_by_region.end(); )
    {
      if (regions_by_name.find(it->first) == regions_by_name.end())
      {
        ErrorLog("%s: Ignoring ROM patch in patch set '%s' for undefined region '%s' in '%s'.", filename.c_str(), patch_set.name.c_str(), it->first.c_str(), game->name.c_str());
        it = patch_set.patches_by_region.erase(it);
      }
      else
        ++it;
    }
  }

  // Loose patches are added, patch sets are added or replace those with the same name
  PatchesByRegion_t &game_patches = m_patches_by_game[game->name];
  for (auto &v: patches_by_region)
    game_patches[v.first].insert(game_patches[v.first].end(), v.second.begin(), v.second.end());
  for (auto &patch_set: patch_sets)
  {
    Game::PatchSet *existing = FindPatchSet(&game->patch_sets, patch_set.name);
    if (existing)
    {
      ErrorLog("%s: Patch set '%s' replaces the one in %s for '%s'.", filename.c_str(), patch_set.name.c_str(), m_base_xml_filename.c_str(), game->name.c_str());
      *existing = patch_set;
    }
    else
      game->patch_sets.push_back(patch_set);
  }
}

bool GameLoader::LoadDefinitionXML(const std::string &filename)
{
  m_xml_filename = filename;
  Util::Config::Node xml("xml");
  if (Util::Config::FromXMLFile(&xml, filename))
  {
    ErrorLog("Game and ROM set definitions could not be loaded! ROMs will not be detected.");
    return true;
  }
  return ParseXML(xml);
}

void GameLoader::FindEquivalentFiles(std::set<File::ptr_t> *equivalent_files, const std::set<File::ptr_t> &a, const std::set<File::ptr_t> &b)
{
  // Copy files that are equivalent between a and b from a (doesn't matter
  // which we actually use) to output
  for (auto &file1: a)
  {
    for (auto &file2: b)
    {
      if (*file1 == *file2)
        equivalent_files->insert(file1);
    }
  }
}

void GameLoader::IdentifyGamesInZipArchive(
  std::set<std::string> *complete_games,
  std::map<std::string, std::set<File::ptr_t>> *files_missing_by_game,
  const ZipArchive &zip,
  const std::map<std::string, RegionsByName_t> &regions_by_game) const
{
  std::map<std::string, std::set<File::ptr_t>> files_required_by_game;
  std::map<std::string, std::set<File::ptr_t>> files_found_by_game;

  // Determine which files each game requires and which files are present in
  // the zip archive. Files belonging to optional regions cannot be used to
  // identify games.
  for (auto &v1: regions_by_game)
  {
    const std::string &game_name = v1.first;
    auto &regions_by_name = v1.second;
    for (auto &v2: regions_by_name)
    {
      Region::ptr_t region = v2.second;
      if (!region->required)
        continue;
      for (const auto &file: region->files)
      {
        // Add each file to the set of required files per game
        files_required_by_game[game_name].insert(file);
        // Check file in ROM definition against all files in zip
        if (FileExistsInZipArchive(file, zip))
          files_found_by_game[game_name].insert(file);
      }
    }
  }

  /*
   * Corner case: some child ROM sets legitimately share files, which can fool
   * us into thinking two games are partially present. Need to remove the one
   * that is not really there by detecting case when only overlapping files
   * exist (the ROM set with more present files is the intended one).
   */
  std::vector<std::string> to_remove;
  for (auto &v1: files_found_by_game)
  {
    auto &game1_name = v1.first;
    auto &game1_files = v1.second;
    for (auto &v2: files_found_by_game)
    {
      auto &game2_name = v2.first;
      auto &game2_files = v2.second;
      if (game1_name == game2_name)
        continue;
      std::set<File::ptr_t> equivalent_files;
      FindEquivalentFiles(&equivalent_files, game1_files, game2_files);
      /*
       * If the these two games have a different number of files in the zip
       * archive, but one consists only of the overlapping files, we can safely
       * conclude that these files represent only the game with the larger
       * number of files present. Otherwise, if only the overlapping files are
       * present for both, we have a genuine ambiguity and hence do nothing.
       */
      if (game1_files.size() != game2_files.size() && equivalent_files.size() == game2_files.size())
        to_remove.push_back(game2_name);
    }
  }
  for (auto &game_name: to_remove)
  {
    files_found_by_game.erase(game_name);
  }

  // Find the missing files for each game we found in the zip archive, then use
  // this to determine whether the complete game exists
  auto compare = [](const File::ptr_t &a, const File::ptr_t &b) { return a->filename < b->filename; };
  for (auto &v: files_found_by_game)
  {
    auto &files_found = v.second;
    auto &files_required = files_required_by_game[v.first];
    auto &files_missing = (*files_missing_by_game)[v.first];
    // Need to sort by filename for set_difference to work
    std::vector<File::ptr_t> files_found_v(files_found.begin(), files_found.end());
    std::vector<File::ptr_t> files_required_v(files_required.begin(), files_required.end());
    std::sort(files_found_v.begin(), files_found_v.end(), compare);
    std::sort(files_required_v.begin(), files_required_v.end(), compare);
    // Use set difference to find missing files
    std::set_difference(
      files_required_v.begin(), files_required_v.end(),
      files_found_v.begin(), files_found_v.end(),
      std::inserter(files_missing, files_missing.end()),
      compare);
    // Is the whole game present?
    if (files_found == files_required)
      complete_games->insert(v.first);
    // Clean up: if no files missing, don't want empty entry in map
    if (files_missing.empty())
      files_missing_by_game->erase(v.first);
  }
}

void GameLoader::ChooseGameInZipArchive(std::string *chosen_game, bool *missing_parent_roms, const ZipArchive &zip, const std::string &zipfilename) const
{
  chosen_game->clear();
  *missing_parent_roms = false;

  // Find complete unmerged games (those that do not need to be merged with a
  // parent). This will pick up child-only ROMs, too, which we prune out later.
  std::set<std::string> complete_games;
  std::map<std::string, std::set<File::ptr_t>> files_missing_by_game;
  IdentifyGamesInZipArchive(&complete_games, &files_missing_by_game, zip, m_regions_by_game);

  // Find complete, merged games
  std::set<std::string> complete_merged_games;
  std::map<std::string, std::set<File::ptr_t>> files_missing_by_merged_game;
  IdentifyGamesInZipArchive(&complete_merged_games, &files_missing_by_merged_game, zip, m_regions_by_merged_game);

  // A complete game named as the zip file is the one wanted: MAME's merged
  // sets hold a parent and its clones in one zip named after the parent, and
  // a clone's own zip is named after it
  {
    std::string stem = std::filesystem::path(zipfilename).stem().string();
    std::transform(stem.begin(), stem.end(), stem.begin(), [](unsigned char c) { return (char) std::tolower(c); });
    bool childOnly = complete_games.count(stem) && IsChildSet(m_game_info_by_game.find(stem)->second);
    if (complete_merged_games.count(stem) || (complete_games.count(stem) && !childOnly))
    {
      chosen_game->assign(stem);
      return;
    }
  }

  /*
   * Find incomplete child games by sorting child games out from the unmerged
   * games results and pruning out complete merged games. Don't care about
   * missing files because they are not neccessarily an error for these games.
   * If one ends up being chosen, we would try to load from a second, parent
   * ROM set.
   */
  std::set<std::string> incomplete_child_games;
  for (auto &v: m_game_info_by_game)
  {
    auto &game_name = v.first;
    if (IsChildSet(v.second))
    {
      if (complete_games.count(game_name) || files_missing_by_game.find(game_name) != files_missing_by_game.end())
      {
        incomplete_child_games.insert(game_name);
        complete_games.erase(game_name);
        files_missing_by_game.erase(game_name);
      }
    }
  }
  for (auto &game_name: complete_merged_games)
  {
    incomplete_child_games.erase(game_name);
  }

  // Complete merged games take highest precedence
  for (auto &game_name: complete_merged_games)
  {
    const std::string &parent = m_game_info_by_game.find(game_name)->second.parent;
    // Complete merged game will be used, so ignore the parent entirely
    complete_games.erase(parent);
    // Complete merged sets will often have some parent ROMs missing (those
    // replaced by the child games). This is not an error, so remove parents of
    // complete merged games from missing file list.
    files_missing_by_game.erase(parent);
  }

  // Any remaining incomplete games from the unmerged set are legitimate errors,
  // but only worth reporting when nothing complete was found: boards share some
  // ROMs (Model 1 and Model 2 both have the geometrizer table ROMs), so a
  // complete set of one game is a partial match for others
  bool found = !complete_merged_games.empty() || !incomplete_child_games.empty() || !complete_games.empty();
  for (auto &v: files_missing_by_game)
  {
    if (found)
      break;
    for (auto &file: v.second)
    {
      ErrorLog("'%s' (CRC32 0x%08x) not found in '%s' for game '%s'.", file->filename.c_str(), file->crc32, zipfilename.c_str(), v.first.c_str());
    }
    ErrorLog("Ignoring game '%s' in '%s' because it is missing files.", v.first.c_str(), zipfilename.c_str());
  }

  // Choose game: complete merged game > incomplete child game > complete
  // unmerged game; among several, the one listed first in the XML file (a
  // family's parent, then its clones in their order)
  auto first = [this](const std::set<std::string> &games) -> std::string
  {
    std::string best;
    size_t bestOrder = SIZE_MAX;
    for (const auto &name : games)
    {
      auto it = m_game_order.find(name);
      size_t order = it != m_game_order.end() ? it->second : SIZE_MAX - 1;
      if (best.empty() || order < bestOrder)
      {
        best = name;
        bestOrder = order;
      }
    }
    return best;
  };
  if (!complete_merged_games.empty())
    chosen_game->assign(first(complete_merged_games));
  else if (!incomplete_child_games.empty())
  {
    // TODO: could use scoring to pick game with most files?
    chosen_game->assign(first(incomplete_child_games));
    *missing_parent_roms = true;  // try to find missing files in parent ROM zip file
  }
  else if (!complete_games.empty())
    chosen_game->assign(first(complete_games));
  else
  {
    ErrorLog("No complete games found in '%s'.", zipfilename.c_str());
    return;
  }

  // Print out which game we chose from valid candidates in the zip file
  std::set<std::string> candidates(complete_games);
  candidates.insert(complete_merged_games.begin(), complete_merged_games.end());
  candidates.insert(incomplete_child_games.begin(), incomplete_child_games.end());
  if (candidates.size() > 1)
    ErrorLog("Multiple games found in '%s' (%s). Loading '%s'.", zipfilename.c_str(), Util::Format(", ").Join(candidates).str().c_str(), chosen_game->c_str());
}

bool GameLoader::ComputeRegionSize(uint32_t *region_size, const GameLoader::Region::ptr_t &region, const ZipArchive &zip) const
{
  // Files in region need not be loaded contiguously. To find region size,
  // use maximum end_addr = offset + stride * (num_chunks - 1) + chunk_size.
  std::vector<uint32_t> end_addr;
  bool error = false;
  for (const auto &file: region->files)
  {
    const ZippedFile *zipped_file = LookupFile(file, zip);
    if (zipped_file)
    {
      if (zipped_file->uncompressed_size != file->size)
      {
        ErrorLog("File '%s' is 0x%x bytes but %s gives 0x%x bytes.", zipped_file->filename.c_str(), zipped_file->uncompressed_size, m_xml_filename.c_str(), file->size);
        error = true;
      }
      if (zipped_file->uncompressed_size % region->chunk_size != 0)
      {
        ErrorLog("File '%s' in '%s' is not sized in %d-byte chunks.", zipped_file->filename.c_str(), zipped_file->zipfilename.c_str(), region->chunk_size);
        error = true;
      }
      uint32_t num_chunks = (uint32_t)(zipped_file->uncompressed_size / region->chunk_size);
      end_addr.push_back(file->offset + region->stride * (num_chunks - 1) + region->chunk_size);
    }
    else
      error = true;
  }
  if (!error)
    *region_size = *std::max_element(end_addr.begin(), end_addr.end());
  return error;
}

static bool ApplyLayout(ROM *rom, const std::string &byte_layout, size_t stride, const std::string &region_name)
{
  // Empty layout means do nothing
  if (byte_layout.empty())
    return false;

  // Validate that the layout string includes the same number of bytes as the region stride. The
  // stride is block size that the ROM files all contribute to. We also verify that each byte is
  // used once and only once.
  if (byte_layout.size() != stride)
  {
    ErrorLog("Byte layout of '%s' region does not match the stride length (%d bytes but should be %d bytes).", region_name.c_str(), byte_layout.size(), stride);
    return true;
  }

  if (stride > 8)
  {
    ErrorLog("Region '%s' has stride larger than 8 (%d), which is currently unsupported.", region_name.c_str(), stride);
    return true;
  }

  std::vector<size_t> byte_offsets;
  for (char c: byte_layout)
  {
    if (isdigit(c))
    {
      byte_offsets.push_back(c - '0');
    }
    else
    {
      ErrorLog("Byte layout of '%s' region contains non-numeric characters. Use single-digit byte indices only.", region_name.c_str());
      return true;
    }
  }

  // Check all byte indices 0..N-1 are present
  std::vector<size_t> sorted(byte_offsets);
  std::sort(sorted.begin(), sorted.end());  // ascending order
  size_t expected_offset = 0;
  for (size_t offset: sorted)
  {
    if (offset != expected_offset)
    {
      ErrorLog("Byte layout of '%s' region must specify all byte offsets exactly once.", region_name.c_str());
      return true;
    }
    expected_offset += 1;
  }

  // Okay, all good. Now we can reshuffle the region memory according to layout.
  uint8_t *buffer = new uint8_t[stride];
  uint8_t *dest = rom->data.get();
  for (size_t dest_offset = 0; (dest_offset + stride) <= rom->size; dest_offset += stride)
  {
    // Copy current region bytes to temporary buffer. The layout offsets refer to this original layout.
    memcpy(buffer, dest + dest_offset, stride);

    // Place the bytes back into the ROM region in the layout order specified.
    for (size_t i = 0; i < stride; i++)
    {
      dest[dest_offset + i] = buffer[byte_offsets[i]];
    }
  }
  delete [] buffer;

  return false; // no error
}

bool GameLoader::LoadRegion(ROM *rom, const GameLoader::Region::ptr_t &region, const ZipArchive &zip) const
{
  bool error = false;

  for (auto &file: region->files)
  {
    std::shared_ptr<uint8_t> tmp;
    uint32_t file_size;
    error |= LoadZippedFile(&tmp, &file_size, file, zip);
    if (!error)
    {
      uint8_t *dest = rom->data.get();
      uint8_t *src = tmp.get();
      if (region->chunk_size == region->stride)
      {
        memcpy(dest + file->offset, src, file_size);
      }
      else
      {
        uint32_t num_chunks = (uint32_t)(file_size / region->chunk_size);
        uint32_t dest_offset = file->offset;
        uint32_t src_offset = 0;
        uint32_t chunk_size = (uint32_t)region->chunk_size;		// cache these as pointer dereferencing cripples performance in a tight loop
        uint32_t stride = (uint32_t)region->stride;
        for (uint32_t i = 0; i < num_chunks; i++)
        {
          memcpy(dest + dest_offset, src + src_offset, chunk_size);
          dest_offset += stride;
          src_offset += chunk_size;
        }
      }
    }
  }

  if (!error)
  {
    error = ApplyLayout(rom, region->byte_layout, region->stride, region->region_name);
  }

  return error;
}

// Returns an empty string if the patch has no expected value or if the
// unpatched ROM contains it. Else, returns a description of the problem.
static std::string CheckExpectedValue(const ROM &rom, const ROM::BigEndianPatch &patch, const std::string &region_name)
{
  if (!patch.has_expected)
    return std::string();
  char text[128];
  uint64_t value = 0;
  if (!rom.Read(&value, patch.offset, patch.bits))
  {
    snprintf(text, sizeof(text), "Offset 0x%x is outside of region ", patch.offset);
    return std::string(text) + "'" + region_name + "'.";
  }
  if (value == patch.expected)
    return std::string();
  int digits = int(patch.bits / 4);
  snprintf(text, sizeof(text), ", the ROM contains 0x%0*llx, not the expected 0x%0*llx.", digits, (unsigned long long) value, digits, (unsigned long long) patch.expected);
  char where[32];
  snprintf(where, sizeof(where), "At offset 0x%x", patch.offset);
  return std::string(where) + " in region '" + region_name + "'" + text;
}

bool GameLoader::LoadROMs(ROMSet *rom_set, const std::string &game_name, const ZipArchive &zip) const
{
  auto it = m_game_info_by_game.find(game_name);
  if (it == m_game_info_by_game.end())
  {
    ErrorLog("Cannot load unknown game '%s'. Is it defined in '%s'?", game_name.c_str(), m_xml_filename.c_str());
    return true;
  }

  // Load up the ROMs
  auto &regions_by_name = IsChildSet(it->second) ? m_regions_by_merged_game.find(game_name)->second : m_regions_by_game.find(game_name)->second;
  LogROMDefinition(game_name, regions_by_name);
  bool error = false;
  for (auto &v: regions_by_name)
  {
    auto &region = v.second;
    uint32_t region_size = 0;
    bool error_loading_region = false;

    // Attempt to load the region
    if (ComputeRegionSize(&region_size, region, zip))
      error_loading_region = true;
    else
    {
      // Load up the ROM region
      auto &rom = rom_set->rom_by_region[region->region_name];
      rom.data.reset(new uint8_t[region_size], std::default_delete<uint8_t[]>());
      rom.size = region_size;
      error_loading_region = LoadRegion(&rom, region, zip);
    }

    if (error_loading_region && !region->required)
    {
      // Failed to load the region but it wasn't required anyway, so remove it
      // and proceed
      rom_set->rom_by_region.erase(region->region_name);
      ErrorLog("Optional ROM region '%s' in '%s' could not be loaded.", region->region_name.c_str(), game_name.c_str());
    }
    else
    {
      // Proceed normally: accumulate errors
      error |= error_loading_region;
    }
  }

  // Attach the patches and do some more error checking here
  auto &patches_by_region = m_patches_by_game.find(game_name)->second;
  for (auto &v: patches_by_region)
  {
    auto &region_name = v.first;
    auto &patches = v.second;
    if (regions_by_name.find(region_name) == regions_by_name.end())
      ErrorLog("%s: Ignoring ROM patch for undefined region '%s' in '%s'.", m_xml_filename.c_str(), region_name.c_str(), game_name.c_str());
    else if (rom_set->rom_by_region.find(region_name) != rom_set->rom_by_region.end())
    {
      ROM &rom = rom_set->rom_by_region[region_name];
      rom.patches.clear();
      for (auto &patch: patches)
      {
        std::string problem = CheckExpectedValue(rom, patch, region_name);
        if (problem.empty())
          rom.patches.push_back(patch);
        else
          ErrorLog("Ignoring ROM patch for '%s'. %s", game_name.c_str(), problem.c_str());
      }
    }
  }

  // Patch sets are added later (ApplyPatchSets), when the settings are known
  for (auto &patch_set: it->second.patch_sets)
  {
    for (auto &v: patch_set.patches_by_region)
    {
      if (regions_by_name.find(v.first) == regions_by_name.end())
        ErrorLog("%s: Ignoring ROM patch in patch set '%s' for undefined region '%s' in '%s'.", m_xml_filename.c_str(), patch_set.name.c_str(), v.first.c_str(), game_name.c_str());
    }
  }
  return error;
}

std::set<std::string> GameLoader::ResolvePatchSets(const Game &game, const std::string &changes, bool log_errors)
{
  std::set<std::string> active;
  for (auto &patch_set: game.patch_sets)
  {
    if (patch_set.default_on)
      active.insert(patch_set.name);
  }

  // Changes are separated by commas and white space
  size_t pos = 0;
  while (pos < changes.size())
  {
    size_t end = changes.find_first_of(", \t", pos);
    if (end == std::string::npos)
      end = changes.size();
    std::string change = changes.substr(pos, end - pos);
    pos = end + 1;
    if (change.empty())
      continue;

    bool on = change[0] != '-';
    std::string name = (change[0] == '+' || change[0] == '-') ? change.substr(1) : change;
    auto it = std::find_if(game.patch_sets.begin(), game.patch_sets.end(), [&name](const Game::PatchSet &p) { return p.name == name; });
    if (it == game.patch_sets.end())
    {
      if (log_errors)
        ErrorLog("Ignoring unknown patch set '%s' for '%s' in the Patches setting.", name.c_str(), game.name.c_str());
      continue;
    }
    if (on)
      active.insert(name);
    else
      active.erase(name);
  }
  return active;
}

std::string GameLoader::PatchSetChanges(const Game &game, const std::set<std::string> &active)
{
  std::string changes;
  for (auto &patch_set: game.patch_sets)
  {
    bool on = active.count(patch_set.name) != 0;
    if (on == patch_set.default_on)
      continue;
    if (!changes.empty())
      changes += ", ";
    changes += (on ? "+" : "-") + patch_set.name;
  }
  return changes;
}

void GameLoader::ApplyPatchSets(ROMSet *rom_set, const Game &game, const std::string &changes)
{
  if (game.patch_sets.empty())
  {
    if (!changes.empty())
      ErrorLog("Ignoring the Patches setting: '%s' has no patch sets.", game.name.c_str());
    return;
  }

  std::set<std::string> active = ResolvePatchSets(game, changes, true);
  std::string names;
  for (auto &patch_set: game.patch_sets)
  {
    if (active.count(patch_set.name) == 0)
      continue;

    // The whole patch set is ignored if one patch does not find its expected
    // value: the set may be for a different version of the ROM
    bool expected = true;
    for (auto &v: patch_set.patches_by_region)
    {
      auto rom_it = rom_set->rom_by_region.find(v.first);
      if (rom_it == rom_set->rom_by_region.end())
        continue;
      for (auto &patch: v.second)
      {
        std::string problem = CheckExpectedValue(rom_it->second, patch, v.first);
        if (!problem.empty())
        {
          ErrorLog("Ignoring patch set '%s' for '%s'. %s", patch_set.name.c_str(), game.name.c_str(), problem.c_str());
          expected = false;
          break;
        }
      }
      if (!expected)
        break;
    }
    if (!expected)
      continue;

    names += (names.empty() ? "" : ", ") + patch_set.name;
    for (auto &v: patch_set.patches_by_region)
    {
      // An undefined region was reported when the game was loaded. An optional
      // region may not have been loaded.
      auto rom_it = rom_set->rom_by_region.find(v.first);
      if (rom_it != rom_set->rom_by_region.end())
        rom_it->second.patches.insert(rom_it->second.patches.end(), v.second.begin(), v.second.end());
    }
  }
  InfoLog("Active patch sets: %s", names.empty() ? "none" : names.c_str());
}

bool GameLoader::Load(Game *game, ROMSet *rom_set, const std::string &zipfilename) const
{
  *game = Game();

  // Read the zip contents
  ZipArchive zip;
  if (LoadZipArchive(&zip, zipfilename))
    return true;

  // Pick the game to load (there could be multiple ROM sets in a zip file)
  std::string chosen_game;
  bool missing_parent_roms = false;
  ChooseGameInZipArchive(&chosen_game, &missing_parent_roms, zip, zipfilename);
  if (chosen_game.empty())
    return true;

  // Return game information to caller
  *game = m_game_info_by_game.find(chosen_game)->second;

  // A merged zip file can hold a clone, so the overlay's name may not be the zip's
  if (!m_overlay_directory.empty())
  {
    std::string overlay = GetOverlayFilename(chosen_game);
    if (m_games_with_overlays.count(chosen_game))
      InfoLog("Overlay for '%s': %s", chosen_game.c_str(), overlay.c_str());
    else
      InfoLog("No overlay for '%s' (looked for %s).", chosen_game.c_str(), overlay.c_str());
  }

  // Bring in additional parent ROM set if needed
  if (missing_parent_roms)
  {
    std::string parent_zipfilename = (std::filesystem::path(zipfilename).parent_path() / (game->parent + ".zip")).make_preferred().string();
    if (LoadZipArchive(&zip, parent_zipfilename))
    {
      ErrorLog("Expected to find parent ROM set of '%s' at '%s'.", game->name.c_str(), parent_zipfilename.c_str());
      return true;
    }
  }

  // Load
  bool error = LoadROMs(rom_set, game->name, zip);
  if (error)
    *game = Game();
  else
    LoadDeviceROMs(rom_set, *game, std::filesystem::path(zipfilename).parent_path().string(), zip);
  return error;
}

/*
 * Device ROMs: the internal ROMs of custom chips that every game on a board
 * shares (MAME's device ROM sets, each a zip of its own next to the game's).
 * They aren't part of any game's ROM set, so a game is complete without them
 * and ROM auditors don't list them; a missing one is left to the emulator to
 * report (the regions are just absent). The game's own zip is searched too.
 */
void GameLoader::LoadDeviceROMs(ROMSet *rom_set, const Game &game, const std::string &rom_dir, const ZipArchive &game_zip) const
{
  struct DeviceROM
  {
    Game::Stepping stepping;  // UNKNOWN: any stepping of the platform
    Game::Platform platform;
    const char *zip;          // without ".zip"
    const char *filename;
    uint32_t crc32;
    uint32_t size;
    const char *region;
  };
  static const DeviceROM device_roms[] =
  {
    { Game::Stepping::UNKNOWN,   Game::PLATFORM_NAMCOSYSTEM22, "namcoc71", "c71.bin", 0x47c623ab, 0x2000, "c71" },  // TMS320C25 DSPs
    { Game::Stepping::NAMCOSYSTEM22,  Game::PLATFORM_NAMCOSYSTEM22, "namcoc74", "c74.bin", 0xa3dce360, 0x4000, "c74" },  // M37702 MCU (Super 22's has no ROM)
    { Game::Stepping::NAMCOSYSTEM21_C67, Game::PLATFORM_NAMCOSYSTEM21, "namcoc67", "c67.bin", 0x6bd8988e, 0x2000, "c67" },  // TMS320C25 DSPs
    { Game::Stepping::NAMCOSYSTEM21_C67, Game::PLATFORM_NAMCOSYSTEM21, "namcoc68", "c68.bin", 0xca64550a, 0x8000, "c68" },  // M37450 I/O MCU
    { Game::Stepping::NAMCOSYSTEM21_WINRUN, Game::PLATFORM_NAMCOSYSTEM21, "namcoc65", "sys2mcpu.bin", 0xa342a97e, 0x2000, "c65" },  // HD63705 I/O MCU
    { Game::Stepping::UNKNOWN,   Game::PLATFORM_NAMCOSYSTEM23, "namco_tssio", "tssioprog.ic3", 0xedad4538, 0x40000, "tssio" },  // TSS-I/O board's H8/3334
    { Game::Stepping::NAMCOSYSTEM22_5, Game::PLATFORM_NAMCOSYSTEM23, "namco_asca1", "asc1_io-a.ic13", 0x77cdf69a, 0x40000, "asca1" },  // ASCA-1 I/O board's H8/3334 (Final Furlong)
    { Game::Stepping::UNKNOWN,   Game::PLATFORM_NAMCOSYSTEM23, "namco_asca3a", "asca-3a.ic14", 0x8e9266e5, 0x40000, "asca3a" },  // ASCA-3A I/O board's H8/3334
    { Game::Stepping::UNKNOWN,   Game::PLATFORM_NAMCOSYSTEM23, "namco_asca3", "asc3_io-c.ic14", 0x2f272a7b, 0x20000, "asca3" },  // ASCA-3 I/O board's H8/3334 (Downhill Bikers)
    { Game::Stepping::NAMCOSYSTEM23_SUPER, Game::PLATFORM_NAMCOSYSTEM23, "namco_asca5", "asc5_io-a.ic14", 0x5964767f, 0x20000, "asca5" },  // ASCA-5 I/O board's H8/3334 (Gunmen Wars, Race On!)
    { Game::Stepping::NAMCOSYSTEM23_EVO2, Game::PLATFORM_NAMCOSYSTEM23, "namco_csz1", "csz1prg0a.8f", 0x8edc36b3, 0x20000, "csz1" }  // CSZ1 MIU-I/O (Crisis Zone's gun board, a TSS-I/O) H8/3334
  };
  for (const auto &d: device_roms)
  {
    if (d.platform != game.platform || (d.stepping != Game::Stepping::UNKNOWN && d.stepping != game.stepping))
      continue;
    auto file = std::make_shared<File>();
    file->filename = d.filename;
    file->size = d.size;
    file->crc32 = d.crc32;
    file->has_crc32 = true;
    ZipArchive device_zip;
    const ZipArchive *zip = &game_zip;
    if (!FileExistsInZipArchive(file, game_zip))
    {
      std::string zipfilename = (std::filesystem::path(rom_dir) / (std::string(d.zip) + ".zip")).make_preferred().string();
      unzFile zf = unzOpen(zipfilename.c_str());   // (quietly: missing is not an error here)
      if (NULL == zf)
        continue;
      unzClose(zf);
      if (LoadZipArchive(&device_zip, zipfilename) || !FileExistsInZipArchive(file, device_zip))
      {
        ErrorLog("'%s' (CRC32 0x%08x) not found in '%s'.", d.filename, d.crc32, zipfilename.c_str());
        continue;
      }
      zip = &device_zip;
    }
    std::shared_ptr<uint8_t> buffer;
    uint32_t size = 0;
    if (LoadZippedFile(&buffer, &size, file, *zip) || size != d.size)
      continue;
    ROM &rom = rom_set->rom_by_region[d.region];
    rom.data = buffer;
    rom.size = size;
    InfoLog("Loaded device ROM '%s' into region '%s'.", d.filename, d.region);
  }
}

std::vector<GameLoader::ROMSetFiles> GameLoader::GetROMSetFiles() const
{
  std::vector<std::pair<size_t, ROMSetFiles>> ordered;
  for (auto &v: m_game_info_by_game)
  {
    const Game &game = v.second;
    // Child sets are merged with their parents
    const RegionsByName_t *regions = nullptr;
    auto merged_it = m_regions_by_merged_game.find(game.name);
    auto it = m_regions_by_game.find(game.name);
    if (merged_it != m_regions_by_merged_game.end())
      regions = &merged_it->second;
    else if (it != m_regions_by_game.end())
      regions = &it->second;
    else
      continue;

    ROMSetFiles rom_set;
    rom_set.game = &game;
    // A file can be in more than one region or at more than one offset
    std::set<std::string> names;
    for (auto &v2: *regions)
    {
      for (auto &file: v2.second->files)
      {
        if (!names.insert(file->filename).second)
          continue;
        ROMSetFile rom_set_file;
        rom_set_file.name = file->filename;
        rom_set_file.size = file->size;
        rom_set_file.crc32 = file->crc32;
        rom_set_file.has_crc32 = file->has_crc32;
        rom_set.files.push_back(rom_set_file);
      }
    }

    auto order_it = m_game_order.find(game.name);
    ordered.emplace_back(order_it != m_game_order.end() ? order_it->second : SIZE_MAX, rom_set);
  }

  std::stable_sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  std::vector<ROMSetFiles> rom_sets;
  for (auto &v: ordered)
    rom_sets.push_back(v.second);
  return rom_sets;
}

GameLoader::GameLoader(const std::string &xml_file, const std::string &overlay_directory)
  : m_base_xml_filename(xml_file),
    m_overlay_directory(overlay_directory)
{
  m_xml_error = LoadDefinitionXML(xml_file);
}
