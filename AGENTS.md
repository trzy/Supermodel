# Instructions for AI coding agents

## Unit tests

Create unit tests sparingly. Add a new test only when a human coder explicitly
asks for one. Don't add tests as part of other work, even when a change seems to
call for one: suggest the test instead, and let the human decide.

The unit tests are standalone programs in `Src/Tests/`, named `Test_*.cpp`. Each
exits with 0 if all of its tests pass. To build and run them, use the platform's
Makefile from the top directory, for example:

    make -f Makefiles/Makefile.OSX tests

CI runs the same target on Windows, Linux, and macOS after each build. A new
test needs its own rule in the Unit Tests section of `Makefiles/Rules.inc`.

## File system paths

Show file system paths in the native format of the OS, for example
`Config\Games.xml` on Windows and `Config/Games.xml` on Linux and macOS. This
applies to all text that a user can see: log and console messages, help text,
and the GUI.

- `FileSystemPath::GetPath()` gives native paths. Join a file name to them as
  text.
- Join other directories and file names with `std::filesystem::path` and its
  `/` operator. Get the text with `.make_preferred().string()`, not with
  `.string()` or `.generic_string()`: the `/` operator does not change the
  separators that the parts already have.
- A path from a setting can contain `/` on Windows. Use
  `FileSystemPath::Native()` when you read it.
- When you print the values of settings themselves, for example in the log of
  the runtime configuration, print them as they are.

## Network links between machines

All network traffic goes through `CNetServer` (`Src/Network/`), with messages
in the format of `Src/Network/NetProtocol.h`. Each message has its own ID; a
connection that sends an ID with no handler is closed. Do not open sockets
yourself.

To link the machines of an arcade system (a communication or link board):

- Use `CNetBoardLink` (`Src/Model3/NetBoardLink.h`) with a new entry in
  `LinkTypes`. Do not use the entry of a different system, even if its data
  looks the same: the IDs are what keep machines of different types apart.
- Give the entry new message IDs. The first two characters identify the
  system, the third the message, and the fourth is the version. Make sure that
  no other entry or subsystem uses them.
- If the data has more than one part, define its layout as packed structures
  with `static_assert`s on their sizes, as `SCSITCPBridgeProtocol.h` does.
  Copy the bytes with `memcpy()`. All numbers are little endian.
- If the format of the data changes, change the version in its IDs.
