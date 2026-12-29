##
## Supermodel
## A Sega Model Series Arcade Emulator.
## Copyright 2003-2026 The Supermodel Team
##
## This file is part of Supermodel.
##
## Supermodel is free software: you can redistribute it and/or modify it under
## the terms of the GNU General Public License as published by the Free
## Software Foundation, either version 3 of the License, or (at your option)
## any later version.
##
## Supermodel is distributed in the hope that it will be useful, but WITHOUT
## ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
## FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
## more details.
##
## You should have received a copy of the GNU General Public License along
## with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
##

#
# Rules.inc
#
# Build rules, included by all (platform-specific) top-level Makefiles.
#


###############################################################################
# Output Locations
###############################################################################

OBJ_DIR = obj$(strip $(BITS))
BIN_DIR = bin$(strip $(BITS))

SUPERMODEL_BINARY = supermodel$(PLATFORM_BINARY_EXTENSION)
POWERPC_DISASSEMBLER_BINARY = ppcd$(PLATFORM_BINARY_EXTENSION)
SCRIPTS_DISASSEMBLER_BINARY = scriptsd$(PLATFORM_BINARY_EXTENSION)


###############################################################################
# Compiler Flags
###############################################################################

#
# Construct Supermodel build options
#
SUPERMODEL_BUILD_FLAGS =

# EXTRA_DEBUG enables render state analyser and additional debugging code by
# defining DEBUG
ifeq ($(strip $(EXTRA_DEBUG)),1)
	SUPERMODEL_BUILD_FLAGS += -DDEBUG
endif

# If built-in debugger enabled, need to define SUPERMODEL_DEBUGGER
ifeq ($(strip $(ENABLE_DEBUGGER)),1)
	SUPERMODEL_BUILD_FLAGS += -DSUPERMODEL_DEBUGGER
endif

# DEBUG will build a debug build but does *not* enable extra debug logging and
# therefore does not modify SUPERMODEL_BUILD_FLAGS

#
# Compiler options
#
ARCH =
OPT = -O3
ifeq ($(strip $(DEBUG)),1)
	OPT = -g	# no optimization; debug mode
endif
WARN = -Wall
CSTD = -std=iso9899:2011
CXXSTD = -std=c++17
LDOPT = -s
ifeq ($(strip $(DEBUG)),1)
	LDOPT =
endif

#
# Construct the compiler (C and C++) and linker flags
#
COMMON_CFLAGS = -c $(ARCH) $(OPT) $(WARN) $(addprefix -I,$(sort $(INCLUDE_DIRS))) -DGLEW_STATIC $(SUPERMODEL_BUILD_FLAGS)
CFLAGS = $(COMMON_CFLAGS) $(CSTD)
CXXFLAGS = $(PLATFORM_CXXFLAGS) $(COMMON_CFLAGS) $(CXXSTD)
LDFLAGS = -o $(BIN_DIR)/$(SUPERMODEL_BINARY) $(PLATFORM_LDFLAGS) $(LDOPT)
CFLAGS_GENERATE_DEPENDENCIES = $(filter-out -c,$(CFLAGS))	# remove -c because clang will warn
CXXFLAGS_GENERATE_DEPENDENCIES = $(filter-out -c,$(CXXFLAGS))


###############################################################################
# Source Files
###############################################################################

SRC_FILES = \
	Src/CPU/PowerPC/PPCDisasm.cpp \
	Src/BlockFile.cpp \
	Src/Version.cpp \
	Src/Pkgs/unzip.cpp \
	Src/Pkgs/ioapi.cpp \
	Src/Model3/93C46.cpp \
	Src/JTAG.cpp \
	Src/Pkgs/glew.cpp \
	Src/Graphics/Shader.cpp \
	Src/Model3/Real3D.cpp \
	Src/Graphics/New3D/GLSLShader.cpp \
	Src/Graphics/New3D/R3DFrameBuffers.cpp \
	Src/Graphics/New3D/New3D.cpp \
	Src/Graphics/New3D/Mat4.cpp \
	Src/Graphics/New3D/Model.cpp \
	Src/Graphics/New3D/PolyHeader.cpp \
	Src/Graphics/New3D/VBO.cpp \
	Src/Graphics/New3D/Vec.cpp \
	Src/Graphics/New3D/R3DShader.cpp \
	Src/Graphics/New3D/R3DFloat.cpp \
	Src/Graphics/New3D/R3DScrollFog.cpp \
	Src/Graphics/New3D/TextureBank.cpp \
	Src/Graphics/FBO.cpp \
	Src/Graphics/Render2D.cpp \
	Src/Graphics/Pro1000Render2D.cpp \
	Src/Graphics/SuperAA.cpp \
	Src/Model3/TileGen.cpp \
	Src/Model3/Model3.cpp \
	Src/Model1/Model1.cpp \
	Src/Model1/Model1Comm.cpp \
	Src/Model1/Model1Geometry.cpp \
	Src/Model1/Model1Geometrizer.cpp \
	Src/Model1/Model1Tilemap.cpp \
	Src/Model1/Model1SoundBoard.cpp \
	Src/Model1/I8251.cpp \
	Src/Model1/YM3438.cpp \
	Src/System32/System32.cpp \
	Src/System32/RF5C68.cpp \
	Src/System32/System32Video.cpp \
	Src/System32/System32Comm.cpp \
	Src/NamcoSystem22/NamcoSystem22.cpp \
	Src/NamcoSystem22/NamcoSystem22Video.cpp \
	Src/NamcoSystem22/NamcoSystem22Link.cpp \
	Src/NamcoSystem22/NamcoSystem22Poly.cpp \
	Src/NamcoSystem21/NamcoSystem21.cpp \
	Src/NamcoSystem21/NamcoSystem21Video.cpp \
	Src/NamcoSystem21/NamcoSystem21WinRun.cpp \
	Src/NamcoSystem23/NamcoSystem23.cpp \
	Src/NamcoSystem23/NamcoSystem23Poly.cpp \
	Src/NamcoSystem23/NamcoFCA1.cpp \
	Src/NamcoSystem23/NamcoGMEN.cpp \
	Src/NamcoSystem23/NamcoAMC.cpp \
	Src/NamcoSystem23/NamcoSTR.cpp \
	Src/NamcoSystem23/NamcoTSSIO.cpp \
	Src/CPU/V60/V60.cpp \
	Src/CPU/V60/V60Disasm.cpp \
	Src/CPU/M37710/M37710.cpp \
	Src/CPU/M37710/M37710Disasm.cpp \
	Src/CPU/TMS32025/TMS32025.cpp \
	Src/CPU/TMS32025/TMS32025Disasm.cpp \
	Src/CPU/M740/M740.cpp \
	Src/CPU/HD63705/HD63705.cpp \
	Src/CPU/MIPS3/R4650.cpp \
	Src/CPU/H8/H8.cpp \
	Src/CPU/H8/H8Periph.cpp \
	Src/CPU/H8/H83002.cpp \
	Src/CPU/H8/H83334.cpp \
	Src/CPU/F2MC16/F2MC16.cpp \
	Src/CPU/F2MC16/MB90611A.cpp \
	Src/CPU/M6809/M6809.cpp \
	Src/CPU/V25/V25.cpp \
	Src/CPU/MB86233/MB86233.cpp \
	Src/CPU/MB86233/MB86233Disasm.cpp \
	Src/Sound/C352.cpp \
	Src/Sound/C140.cpp \
	Src/Sound/YM2151.cpp \
	Src/Sound/MultiPCM.cpp \
	Src/Graphics/Model1Render.cpp \
	Src/Graphics/System32Render.cpp \
	Src/Graphics/NamcoSystem22Render.cpp \
	Src/Graphics/NamcoSystem21Render.cpp \
	Src/Graphics/NamcoSystem23Render.cpp \
	Src/Pkgs/ymfm/ymfm_opn.cpp \
	Src/Pkgs/ymfm/ymfm_opm.cpp \
	Src/Pkgs/ymfm/ymfm_adpcm.cpp \
	Src/Pkgs/ymfm/ymfm_ssg.cpp \
	Src/Model2/Model2.cpp \
	Src/CPU/I960/I960.cpp \
	Src/CPU/I960/I960Disasm.cpp \
	Src/CPU/SHARC/SHARC.cpp \
	Src/CPU/SHARC/SHARCDisasm.cpp \
	Src/CPU/MB86235/MB86235.cpp \
	Src/CPU/MB86235/MB86235Disasm.cpp \
	Src/Model2/Model2Comm.cpp \
	Src/Model2/Model2DriveBoard.cpp \
	Src/Model2/Model2Video.cpp \
	Src/Model2/Sega315_5838.cpp \
	Src/Pro1000/Pro1000.cpp \
	Src/Pro1000/UART.cpp \
	Src/Pro1000/8259.cpp \
	Src/Pro1000/SCANPSC100F.cpp \
	Src/Pro1000/SCSITCPBridge.cpp \
	Src/Pro1000/SCSIHostAdapter.cpp \
	Src/Pro1000/SyntheticSCSIROM.cpp \
	Src/CPU/PowerPC/ppc.cpp \
	Src/OSD/SDL/Main.cpp \
	Src/OSD/SDL/Audio.cpp \
	Src/OSD/SDL/Gui.cpp \
	Src/Model3/SoundBoard.cpp \
	Src/Sound/SCSP.cpp \
	Src/Sound/SCSPDSP.cpp \
	Src/CPU/68K/68K.cpp \
	$(OBJ_DIR)/m68kcpu.c \
	$(OBJ_DIR)/m68kopnz.c \
	$(OBJ_DIR)/m68kopdm.c \
	$(OBJ_DIR)/m68kopac.c \
	$(OBJ_DIR)/m68kops.c \
	Src/Model3/DSB.cpp \
	Src/CPU/Z80/Z80.cpp \
	Src/Model3/IRQ.cpp \
	Src/Model3/53C810.cpp \
	Src/Model3/PCI.cpp \
	Src/Model3/RTC72421.cpp \
	Src/Model3/BillBoard.cpp \
	Src/Model3/DriveBoard/DriveBoard.cpp \
	Src/Model3/DriveBoard/WheelBoard.cpp \
	Src/Model3/DriveBoard/JoystickBoard.cpp \
	Src/Model3/DriveBoard/SkiBoard.cpp \
	Src/Model3/DriveBoard/Z80CTC.cpp \
	Src/Model3/MPC10x.cpp \
	Src/Inputs/Input.cpp \
	Src/Inputs/Inputs.cpp \
	Src/Inputs/InputSource.cpp \
	Src/Inputs/InputSystem.cpp \
	Src/Inputs/InputTypes.cpp \
	Src/Inputs/MultiInputSource.cpp \
	Src/OSD/SDL/SDLInputSystem.cpp \
	Src/OSD/SDL/Crosshair.cpp \
	Src/OSD/Outputs.cpp \
	Src/OSD/RefreshRate.cpp \
	Src/Sound/MPEG/MpegAudio.cpp \
	Src/Model3/Crypto.cpp \
	Src/OSD/Logger.cpp \
	Src/OSD/Thread.cpp \
	Src/OSD/ConsoleInput.cpp \
	Src/Util/Format.cpp \
	Src/Util/NewConfig.cpp \
	Src/Util/ByteSwap.cpp \
	Src/Util/ConfigBuilders.cpp \
	Src/GameLoader.cpp \
	Src/DATFile.cpp \
	Src/Pkgs/tinyxml2.cpp \
	Src/Pkgs/imgui/imgui.cpp \
	Src/Pkgs/imgui/imgui_draw.cpp \
	Src/Pkgs/imgui/imgui_impl_sdl2.cpp \
	Src/Pkgs/imgui/imgui_impl_opengl3.cpp \
	Src/Pkgs/imgui/imgui_tables.cpp \
	Src/Pkgs/imgui/imgui_widgets.cpp \
	Src/ROMSet.cpp \
	Src/OSD/SDL/NetOutputs.cpp \
	Src/Network/NetServer.cpp \
	Src/Network/TCPConnection.cpp \
	Src/Model3/NetBoard.cpp \
	Src/Model3/NetBoardLink.cpp \
	Src/Model3/SimNetBoard.cpp \
	$(PLATFORM_SRC_FILES)

ifeq (,$(findstring -DSUPERMODEL_OSX,$(PLATFORM_CXXFLAGS)))
	# -DSUPERMODEL_OSX not present: we are not compiling for macOS and can
	# therefore include the legacy renderer
	SRC_FILES += \
		Src/Graphics/Legacy3D/Error.cpp \
		Src/Graphics/Legacy3D/Legacy3D.cpp \
		Src/Graphics/Legacy3D/Models.cpp \
		Src/Graphics/Legacy3D/TextureRefs.cpp
endif

ifeq ($(strip $(ENABLE_DEBUGGER)),1)
	SRC_FILES += \
		Src/Debugger/Debugger.cpp \
		Src/Debugger/ConsoleDebugger.cpp \
		Src/Debugger/SupermodelDebugger.cpp \
		Src/Debugger/CPUDebug.cpp \
		Src/Debugger/AddressTable.cpp \
		Src/Debugger/Breakpoint.cpp \
		Src/Debugger/CodeAnalyser.cpp \
		Src/Debugger/Exception.cpp \
		Src/Debugger/Interrupt.cpp \
		Src/Debugger/DebuggerIO.cpp \
		Src/Debugger/Label.cpp \
		Src/Debugger/Register.cpp \
		Src/Debugger/Watch.cpp \
		Src/Debugger/CPU/PPCDebug.cpp \
		Src/Debugger/CPU/68KDebug.cpp \
		Src/Debugger/CPU/Musashi68KDebug.cpp \
		Src/Debugger/CPU/Z80Debug.cpp
endif

#
# Sorted-path compile order
#
OBJ_FILES = $(foreach file,$(SRC_FILES),$(OBJ_DIR)/$(basename $(notdir $(file))).o)

#
# Deduce include directories from the source file list. The sort function
# removes duplicates and is used to construct a set.
#
INCLUDE_DIRS = $(sort $(foreach file,$(SRC_FILES),$(dir	$(file))))


###############################################################################
# Targets
###############################################################################

#
# Default target: build Supermodel binary. Must be specified *before* the auto-
# generated dependencies because otherwise, make gets confused for some reason
# and thinks the default target is just one of the object files.
#
# PLATFORM_TARGETS are additional platform-specific targets. The platform
# Makefile must set it before it includes this file.
#
all:	$(BIN_DIR)/$(POWERPC_DISASSEMBLER_BINARY) $(BIN_DIR)/$(SCRIPTS_DISASSEMBLER_BINARY) $(BIN_DIR)/$(SUPERMODEL_BINARY) $(PLATFORM_TARGETS)

#
# Release target: used only to create official builds stamped with the Git
# revision. Double-colon rules should force ordered execution.
#
.PHONY: clean
.PHONY: set_git_revision
.PHONY: print_message
.PHONY: version
release:: set_git_revision
release:: print_message
release:: clean
release:: all

#
# Github release flow.
#
# PLATFORM_PKG_FILES are additional platform-specific files. The package puts
# them next to the Supermodel binary. The platform Makefile must set it before
# it includes this file.
#
PKG_FILES += $(BIN_DIR)/$(SUPERMODEL_BINARY) Docs/README.txt Docs/LICENSE.txt Config Assets $(PLATFORM_PKG_FILES)

pkg: pkg/$(PKG_TYPE)
	$(info Cleaning up            : $(PKG_STAGE_PATH))
	$(SILENT)cd pkg && rm -r $(notdir $(PKG_STAGE_PATH))

pkg/tgz: pkg/stage
	$(info Creating package       : $(PKG_PATH))
	$(SILENT)tar -C pkg -czf $(PKG_PATH) $(notdir $(PKG_STAGE_PATH))

pkg/zip: pkg/stage
	$(info Creating package       : $(PKG_STAGE_PATH).zip)
	$(SILENT)cd pkg && zip -r $(notdir $(PKG_PATH)) $(notdir $(PKG_STAGE_PATH))

pkg/stage:: set_git_revision

pkg/stage:: all

pkg/stage:: pkg/path
	$(info Staging package        : $(PKG_STAGE_PATH))
	$(SILENT)rm -rf $(PKG_PATH) $(PKG_STAGE_PATH) ; mkdir -p $(PKG_STAGE_PATH)
	$(SILENT)tar -cf - $(PKG_FILES) | tar -C $(PKG_STAGE_PATH) -xf -
	$(SILENT)cd $(PKG_STAGE_PATH) && \
	  mkdir NVRAM Saves ROMs && \
	  echo "NVRAM files go here." > NVRAM/DIR.txt && \
	  echo "Save states go here." > Saves/DIR.txt && \
	  echo "Recommended (but not mandatory) location for ROM sets." > ROMs/DIR.txt && \
	  mv $(BIN_DIR)/$(SUPERMODEL_BINARY) . && rmdir $(BIN_DIR) && \
	  $(foreach file,$(PLATFORM_PKG_FILES),mv $(file) . && rmdir $(patsubst %/,%,$(dir $(file))) &&) \
	  mv Docs//* . && rmdir Docs
	$(info Generating             : $(PKG_STAGE_PATH)/CHANGES.txt)
	$(SILENT)./Scripts/changelog.sh $(PKG_STAGE_PATH)/CHANGES.txt

pkg/path: all
	$(eval VERSION := $(READ_VERSION))
	$(if $(VERSION),,$(error Unable to get the version from $(BIN_DIR)/$(SUPERMODEL_BINARY)))
	$(eval PKG_STAGE_PATH = pkg/supermodel-$(VERSION))
	$(eval PKG_PATH = pkg/supermodel-$(VERSION).$(PKG_TYPE))
	@echo $(PKG_PATH)

#
# Sets a GIT_REVISION variable based on the git sha and passes it to the build,
# where SupermodelVersion() prepends the version number. Version.cpp is the only
# file that uses it.
#
set_git_revision:
	$(eval GIT_REVISION = $(strip $(subst ',,$(shell git show -s --format=%cd --date=format:%Y%m%d HEAD)-git-$(shell git rev-parse --short HEAD))))
	$(eval SUPERMODEL_BUILD_FLAGS += -DSUPERMODEL_GIT_REVISION=\"$(GIT_REVISION)\")

#
# Prints a message containing the Git revision to stdout for informational
# purposes only.
#
print_message: set_git_revision
	$(info Building Supermodel Git Revision $(GIT_REVISION))

#
# The version as reported by the built binary, without the program name. The
# path is quoted because the Windows Command Prompt would otherwise treat the
# slash as the start of a command line switch.
#
READ_VERSION = $(lastword $(shell "$(BIN_DIR)/$(SUPERMODEL_BINARY)" -version))

#
# Print *only* the version directly. Requires Supermodel to have been built.
#
version:
	$(eval VERSION := $(READ_VERSION))
	$(if $(VERSION),,$(error Unable to get the version from $(BIN_DIR)/$(SUPERMODEL_BINARY)))
	@echo $(VERSION)

#
# Supermodel binary
#
$(BIN_DIR)/$(SUPERMODEL_BINARY):	$(BIN_DIR) $(OBJ_FILES)
	$(info --------------------------------------------------------------------------------)
	$(info Linking Supermodel     : $(BIN_DIR)/$(SUPERMODEL_BINARY))
	$(SILENT)$(LD) $(OBJ_FILES) $(LDFLAGS)
	$(info --------------------------------------------------------------------------------)

#
# PowerPC disassembler binary (we assume $(LD) can also compile here, which is
# sloppy). $(PLATFORM_DIRS) is required on macOS, whose $(PLATFORM_LDFLAGS)
# pulls in Frameworks that must be downloaded.
#
$(BIN_DIR)/$(POWERPC_DISASSEMBLER_BINARY):  $(BIN_DIR) Src/CPU/PowerPC/PPCDisasm.cpp $(PLATFORM_DIRS)
	$(info --------------------------------------------------------------------------------)
	$(info Building Disassembler  : $(BIN_DIR)/$(POWERPC_DISASSEMBLER_BINARY))
	$(SILENT)$(LD) -o $(BIN_DIR)/$(POWERPC_DISASSEMBLER_BINARY) Src/CPU/PowerPC/PPCDisasm.cpp -DSTANDALONE $(OPT) $(WARN) $(addprefix -I,$(sort $(INCLUDE_DIRS))) $(CXXSTD) $(PLATFORM_LDFLAGS)
	$(info --------------------------------------------------------------------------------)

#
# 53C810 SCRIPTS disassembler binary (we assume $(LD) can also compile here,
# which is sloppy). $(PLATFORM_DIRS) is required on macOS, whose
# $(PLATFORM_LDFLAGS) pulls in Frameworks that must be downloaded.
#
$(BIN_DIR)/$(SCRIPTS_DISASSEMBLER_BINARY):  $(BIN_DIR) Src/Model3/53C810Disasm.cpp $(PLATFORM_DIRS)
	$(info --------------------------------------------------------------------------------)
	$(info Building Disassembler  : $(BIN_DIR)/$(SCRIPTS_DISASSEMBLER_BINARY))
	$(SILENT)$(LD) -o $(BIN_DIR)/$(SCRIPTS_DISASSEMBLER_BINARY) Src/Model3/53C810Disasm.cpp -DSTANDALONE $(OPT) $(WARN) $(addprefix -I,$(sort $(INCLUDE_DIRS))) $(CXXSTD) $(PLATFORM_LDFLAGS)
	$(info --------------------------------------------------------------------------------)

#
# Directory to which binary will be written. Note that Supermodel is never
# packaged with this directory.
#
$(BIN_DIR):
	$(info Creating directory     : $(BIN_DIR))
	$(SILENT)mkdir $(BIN_DIR)

#
# Object directory
#
$(OBJ_DIR): | $(PLATFORM_DIRS)
	$(info Creating directory     : $(OBJ_DIR))
	$(SILENT)mkdir $(OBJ_DIR)


###############################################################################
# Unit Tests
###############################################################################

#
# "make tests" builds and runs the unit tests. Each test is a standalone program
# that exits with 0 if all of its tests pass, and make stops at the first one
# that fails. A test links the emulator's object files, compiled with the same
# flags, but not SDL: the platform Makefile gives the libraries that such a
# program needs in $(PLATFORM_TEST_LDFLAGS).
#

TEST_THREAD_BINARY = $(BIN_DIR)/Test_Thread$(PLATFORM_BINARY_EXTENSION)
TEST_CONFIG_BINARY = $(BIN_DIR)/Test_Config$(PLATFORM_BINARY_EXTENSION)
TEST_GAMESXML_BINARY = $(BIN_DIR)/Test_GamesXML$(PLATFORM_BINARY_EXTENSION)
TEST_THREAD_OBJ_FILES = $(OBJ_DIR)/Test_Thread.o $(OBJ_DIR)/Thread.o
TEST_CONFIG_OBJ_FILES = $(OBJ_DIR)/Test_Config.o $(OBJ_DIR)/NewConfig.o $(OBJ_DIR)/ConfigBuilders.o $(OBJ_DIR)/Format.o $(OBJ_DIR)/tinyxml2.o $(OBJ_DIR)/Logger.o
TEST_GAMESXML_OBJ_FILES = $(OBJ_DIR)/Test_GamesXML.o $(OBJ_DIR)/GameLoader.o $(OBJ_DIR)/ROMSet.o $(OBJ_DIR)/unzip.o $(OBJ_DIR)/ioapi.o $(OBJ_DIR)/NewConfig.o $(OBJ_DIR)/ConfigBuilders.o $(OBJ_DIR)/Format.o $(OBJ_DIR)/tinyxml2.o $(OBJ_DIR)/Logger.o
TEST_OBJ_FILES = $(sort $(TEST_THREAD_OBJ_FILES) $(TEST_CONFIG_OBJ_FILES) $(TEST_GAMESXML_OBJ_FILES))

#
# The messages use echo rather than $(info), which make prints for the whole
# recipe before it runs any of it. Test_GamesXML checks Config/Games.xml, a path
# relative to the top directory, where make runs.
#
.PHONY: tests
tests: $(TEST_THREAD_BINARY) $(TEST_CONFIG_BINARY) $(TEST_GAMESXML_BINARY)
	@echo --------------------------------------------------------------------------------
	@echo Running unit test: $(TEST_THREAD_BINARY)
	$(SILENT)$(TEST_THREAD_BINARY)
	@echo --------------------------------------------------------------------------------
	@echo Running unit test: $(TEST_CONFIG_BINARY)
	$(SILENT)$(TEST_CONFIG_BINARY)
	@echo --------------------------------------------------------------------------------
	@echo Running unit test: $(TEST_GAMESXML_BINARY)
	$(SILENT)$(TEST_GAMESXML_BINARY) Config/Games.xml
	@echo --------------------------------------------------------------------------------

$(TEST_THREAD_BINARY): $(TEST_THREAD_OBJ_FILES) | $(BIN_DIR)
	$(info Linking unit test      : $@)
	$(SILENT)$(LD) $(TEST_THREAD_OBJ_FILES) -o $@ $(PLATFORM_TEST_LDFLAGS) $(LDOPT)

$(TEST_CONFIG_BINARY): $(TEST_CONFIG_OBJ_FILES) | $(BIN_DIR)
	$(info Linking unit test      : $@)
	$(SILENT)$(LD) $(TEST_CONFIG_OBJ_FILES) -o $@ $(PLATFORM_TEST_LDFLAGS) $(LDOPT)

$(TEST_GAMESXML_BINARY): $(TEST_GAMESXML_OBJ_FILES) | $(BIN_DIR)
	$(info Linking unit test      : $@)
	$(SILENT)$(LD) $(TEST_GAMESXML_OBJ_FILES) -o $@ $(PLATFORM_TEST_LDFLAGS) $(LDOPT)


###############################################################################
# Rules
###############################################################################

#
# Create list of auto-generated dependency files (which contain rules that make
# understands) and include them all.
#
AUTODEPS := $(patsubst %.o,%.d,$(sort $(OBJ_FILES) $(TEST_OBJ_FILES)))
-include $(AUTODEPS)

#
# VPATH is the search path for files. This trick allows a single %.cpp rule to
# be matched against files in sub-directories of Src/. The unit tests in
# Src/Tests/ aren't in $(SRC_FILES), so their directory is added here.
#
VPATH = $(INCLUDE_DIRS) Src/Tests/

#
# Compilation rules that both auto-generate the dependency files and compile
# the source code. This technique is described in the reply by user "rr-" at:
# https://stackoverflow.com/questions/8025766/makefile-auto-dependency-generation
#
$(OBJ_DIR)/%.o:	%.cpp | $(OBJ_DIR)
	$(info Generating dependencies: $< -> $(OBJ_DIR)/$(*F).d)
	$(SILENT)$(CXX) -MM -MP -MT $(OBJ_DIR)/$(*F).o -MT $(OBJ_DIR)/$(*F).d $(CXXFLAGS_GENERATE_DEPENDENCIES) $< > $(OBJ_DIR)/$(*F).d
	$(info Compiling              : $< -> $@)
	$(SILENT)$(CXX) $(CXXFLAGS) $< -o $@

# Always recompile so that __DATE__ in Version.cpp is the date of the build
.PHONY: FORCE
FORCE:
$(OBJ_DIR)/Version.o: FORCE

# Suppress all warnings for third-party packages that we cannot modify
$(OBJ_DIR)/glew.o: CFLAGS += -w

$(OBJ_DIR)/%.o:	%.c | $(OBJ_DIR)
	$(info Generating dependencies: $< -> $(OBJ_DIR)/$(*F).d)
	$(SILENT)$(CC) -MM -MP -MT $(OBJ_DIR)/$(*F).o -MT $(OBJ_DIR)/$(*F).d $(CFLAGS_GENERATE_DEPENDENCIES) $< > $(OBJ_DIR)/$(*F).d
	$(info Compiling              : $< -> $@)
	$(SILENT)$(CC) $(CFLAGS) $< -o $@

#
# Musashi 68K emulator
#
# All generated source files are emitted to the object directory. For MSVC,
# INLINE must be redefined as "static __inline", which is the syntax in C mode.
#
# The .exe suffix is absolutely required for native Windows non-MSYS builds!
#

MUSASHI_OUTFILE = $(OBJ_DIR)/m68kmake.exe # do not remove the .exe suffix!
MUSASHI_CFLAGS = -ISrc/CPU/68K/Musashi -I$(OBJ_DIR) -DINLINE="static inline" -Wno-unused-variable
MUSASHI_LDFLAGS = -o $(MUSASHI_OUTFILE) $(OBJ_DIR)/m68kmake.o -s

$(MUSASHI_OUTFILE): Src/CPU/68K/Musashi/m68kmake.c Src/CPU/68K/Musashi/m68k_in.c | $(OBJ_DIR)
	$(info --------------------------------------------------------------------------------)
	$(info Compiling              : $< -> $(OBJ_DIR)/m68kmake.o)
	$(SILENT)$(CC) $< $(CFLAGS) -o $(OBJ_DIR)/m68kmake.o
	$(info Linking                : $(MUSASHI_OUTFILE))
	$(SILENT)$(LD) $(MUSASHI_LDFLAGS)

# A pattern rule, unlike several explicit targets, tells make that one run of the generator makes all of these
# files. Otherwise a parallel build runs it once per file and the runs overwrite files that are being compiled.
%/m68kops.h %/m68kops.c %/m68kopac.c %/m68kopdm.c %/m68kopnz.c:	$(MUSASHI_OUTFILE) Src/CPU/68K/Musashi/m68k_in.c Src/CPU/68K/Musashi/m68k.h Src/CPU/68K/Musashi/m68kconf.h | $(OBJ_DIR)
	$(info Generating 68K emulator: $@)
	@$(MUSASHI_OUTFILE) $(OBJ_DIR) Src/CPU/68K/Musashi/m68k_in.c

$(OBJ_DIR)/m68kcpu.o:	Src/CPU/68K/Musashi/m68kcpu.c $(OBJ_DIR)/m68kops.h Src/CPU/68K/Musashi/m68k.h Src/CPU/68K/Musashi/m68kconf.h | $(OBJ_DIR)
	$(info Compiling              : $< -> $@)
	@$(CC) $< $(CFLAGS) $(MUSASHI_CFLAGS) -o $(OBJ_DIR)/m68kcpu.o

$(OBJ_DIR)/m68kops.o:	$(OBJ_DIR)/m68kops.c $(OBJ_DIR)/m68kops.h Src/CPU/68K/Musashi/m68k.h Src/CPU/68K/Musashi/m68kconf.h $(MUSASHI_OUTFILE) | $(OBJ_DIR)
	$(info Compiling              : $< -> $@)
	@$(CC) $< $(CFLAGS) $(MUSASHI_CFLAGS) -o $@

$(OBJ_DIR)/m68kopac.o: $(OBJ_DIR)/m68kopac.c $(OBJ_DIR)/m68kops.h Src/CPU/68K/Musashi/m68k.h Src/CPU/68K/Musashi/m68kconf.h $(MUSASHI_OUTFILE) | $(OBJ_DIR)
	$(info Compiling              : $< -> $@)
	@$(CC) $< $(CFLAGS) $(MUSASHI_CFLAGS) -o $@

$(OBJ_DIR)/m68kopdm.o: $(OBJ_DIR)/m68kopdm.c $(OBJ_DIR)/m68kops.h Src/CPU/68K/Musashi/m68k.h Src/CPU/68K/Musashi/m68kconf.h $(MUSASHI_OUTFILE) | $(OBJ_DIR)
	$(info Compiling              : $< -> $@)
	@$(CC) $< $(CFLAGS) $(MUSASHI_CFLAGS) -o $@

$(OBJ_DIR)/m68kopnz.o: $(OBJ_DIR)/m68kopnz.c $(OBJ_DIR)/m68kops.h Src/CPU/68K/Musashi/m68k.h Src/CPU/68K/Musashi/m68kconf.h $(MUSASHI_OUTFILE) | $(OBJ_DIR)
	$(info Compiling              : $< -> $@)
	@$(CC) $< $(CFLAGS) $(MUSASHI_CFLAGS) -o $@
