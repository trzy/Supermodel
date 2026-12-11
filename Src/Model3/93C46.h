/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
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
 * 93C46.h
 * 
 * Header file defining the C93C46 class: 93C46 EEPROM.
 */

#ifndef INCLUDED_93C46_H
#define INCLUDED_93C46_H

#include "BlockFile.h"
#include "Types.h"
#include <cstdint>
#include <functional>

/*
 * C93C46:
 *
 * 93C46 serial EEPROM.
 */
class C93C46
{
public:
	/*
	 * SetContents(words, count):
	 *
	 * Sets the memory contents, e.g. to a default image (registers past
	 * count are left unchanged).
	 *
	 * Parameters:
	 *		words	16-bit register values, register 0 first.
	 *		count	Number of registers (at most 64).
	 */
	void SetContents(const UINT16 *words, unsigned count)
	{
		for (unsigned i = 0; i < count && i < 64; i++)
			regs[i] = words[i];
	}

	/*
	 * SetProgrammingTimes(clock, writeTime, writeAllTime, eraseTime,
	 *                     eraseAllTime):
	 *
	 * Makes the chip busy for a time after each write or erase, as a real
	 * 93C46 is (by default it is busy for only a few reads after CS goes
	 * low). The times are in the clock's units.
	 *
	 * Parameters:
	 *		clock			Returns the current time.
	 *		writeTime		WRITE.
	 *		writeAllTime	WRALL.
	 *		eraseTime		ERASE.
	 *		eraseAllTime	ERAL.
	 */
	void SetProgrammingTimes(std::function<uint64_t()> clock, uint64_t writeTime, uint64_t writeAllTime,
	                         uint64_t eraseTime, uint64_t eraseAllTime);

	/*
	 * GetReadyTime(void):
	 * SetReadyTime(time):
	 *
	 * When the write or erase in progress completes (in the clock's units;
	 * only with SetProgrammingTimes()), for saving and restoring it.
	 */
	uint64_t GetReadyTime(void) const { return readyTime; }
	void SetReadyTime(uint64_t time) { readyTime = time; }

	/*
	 * SaveState(SaveState):
	 *
	 * Saves an image of the current device state.
	 *
	 * Parameters:
	 *		SaveState	Block file to save state information to.
	 *		name		Its block name (a second EEPROM needs its own).
	 */
	void SaveState(CBlockFile *SaveState, const char *name = "93C46");

	/*
	 * LoadState(SaveState):
	 *
	 * Loads and a state image.
	 *
	 * Parameters:
	 *		SaveState	Block file to load state information from.
	 */
	void LoadState(CBlockFile *SaveState, const char *name = "93C46");
	
	/*
	 * Clear(void):
	 *
	 * Clears the EEPROM contents by writing all 1's.
	 */
	void Clear(void);
	
	/*
	 * Write(pinCS, pinCLK, pinDI):
	 *
	 * Write to the EEPROM. All inputs must be either 0 or 1 only!
	 *
	 * Parameters:
	 *		pinCS	Chip select.
	 *		pinCLK	Serial data clock.
	 *		pinDI	Serial data input.
	 */
	void Write(unsigned pinCS, unsigned pinCLK, unsigned pinDI);
	
	/*
	 * Read(void):
	 *
	 * Read from the EEPROM.
	 *
	 * Returns:
	 *		The serial data output bit (either a 1 or 0).
	 */
	unsigned Read(void);
	
	/*
	 * Reset(void):
	 *
	 * Resets the device, putting it into a locked state. Does not modify the
	 * memory.
	 */
	void Reset(void);
	
	/*
	 * Init(void):
	 *
	 * One-time initialization of the context. Must be called prior to all
	 * other members.
	 */
	void Init(void);
	 
	/*
	 * C93C46(void):
	 * ~C93C46(void):
	 *
	 * Constructor and destructor.
	 */
	C93C46(void);
	~C93C46(void);
	
private:
	UINT16		regs[64];	// memory: 64 16-bit registers
	unsigned	CS, CLK, DI, DO;	// pins
	UINT32		bitBufferOut;	// bits to be shifted out
	UINT32		bitBufferIn;	// stores bits as they are shifted in
	int			bitsOut;		// how many bits have been shifted out
	bool		receiving;		// if true, accepting data, if false, sending data out (read commands)
	unsigned	addr;			// latched address
	int			busyCycles;		// when > 0, counts down delay cycles and indicates busy (with programming times: < 0 after a command, until CS goes low)
	bool		locked;			// whether the EEPROM is in a locked state

	// time-based busy period (SetProgrammingTimes())
	std::function<uint64_t()>	clock;
	uint64_t	writeTime = 0, writeAllTime = 0, eraseTime = 0, eraseAllTime = 0;
	uint64_t	readyTime = 0;	// when the write or erase in progress completes

	void		StartProgramming(uint64_t duration);
	void		CommandDone(void);
};


#endif	// INCLUDED_93C46_H
