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
