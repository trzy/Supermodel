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

#ifndef INCLUDED_INPUTTYPES_H
#define INCLUDED_INPUTTYPES_H

#include "Types.h"
#include "Input.h"
#include <memory>

// All the input subclasses have been grouped together here as they are very simple classes

/*
 * Represents a switch input (such as a button or 8-way joystick switch) whose value can be either on (usually 1) or off (usually 0).
 */
class CSwitchInput : public CInput
{
private:
	// On and off values
	UINT16 m_offVal;
	UINT16 m_onVal;

public:
	CSwitchInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, const char *defaultMapping, 
		UINT16 offVal = 0x00, UINT16 onVal = 0x01);

	/*
	 * Polls (updates) the input, updating its value from the input source
	 */
	void Poll();

	/*
	 * Returns true if the input was pressed during last update (ie currently on but previously off)
	 */
	bool Pressed() const;

	/*
	 * Returns true if the input was released duing last update (ie currently off but previously on)
	 */
	bool Released() const;
};

/*
 * Represents an analog input (such as a pedal) whose value ranges from a minimum 'off' value (usually 0) to a maximum 'on' value (usually 0xFF).
 */
class CAnalogInput : public CInput
{
private:
	// Min and max values
	UINT16 m_minVal;
	UINT16 m_maxVal;

public:
	CAnalogInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, const char *defaultMapping, 
		UINT16 minVal = 0x00, UINT16 maxVal = 0xFF);

	/*
	 * Polls (updates) the input, updating its value from the input source
	 */
	void Poll();

	/*
	 * Returns true if the input is currently activated
	 */
	bool HasValue() const;

	/*
	 * Returns current value as a fraction 0.0 to 1.0 of the full range
	 */
	double ValueAsFraction() const;
};

/*
 * Represents an axis input (such as a joystick axis, lightgun axis or steering wheel) whose value ranges from a minimum value (usually 0) to a maximum 
 * value (usually 0xFF) with an off value (usually 0x80) somewhere in-between.
 * As well as having its own input source it takes two analog inputs that can represent the negative and positive ranges of the axis. 
 */
class CAxisInput : public CInput
{
private:
	// Analog inputs that represent the negative and positive range of the axis
	std::shared_ptr<CAnalogInput> m_negInput;
	std::shared_ptr<CAnalogInput> m_posInput;

	// Min, off and max values
	UINT16 m_minVal;
	UINT16 m_offVal;
	UINT16 m_maxVal;
	
public:
	CAxisInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, const char *defaultMapping, std::shared_ptr<CAnalogInput> negInput, std::shared_ptr<CAnalogInput> posInput,
		UINT16 minVal = 0x00, UINT16 offVal = 0x80, UINT16 maxVal = 0xFF);

	/*
	 * Polls (updates) the input, updating its value from the switch inputs and/or input source
	 */
	void Poll();

	/*
	 * Returns true if the input is currently activated (ie axis is not centered)
	 */
	bool HasValue() const;

	/*
	 * Returns current value as a fraction -1.0 to 1.0
	 */ 
	double ValueAsFraction() const;
};

/*
 * Represents a 4-gear shift input whose value ranges from 0 to 4, where neutral is 0 and 1-4 represents a gear selection.
 * It takes six switch inputs that combine together to control the gear shifting.  The first four inputs can set the gear 
 * directly, while the last two allow shifting up or down through the gears.
 */
class CGearShift4Input : public CInput
{
private:
	// Five switch inputs for gears 1-4 and N
	std::shared_ptr<CSwitchInput> m_shift1Input;
	std::shared_ptr<CSwitchInput> m_shift2Input;
	std::shared_ptr<CSwitchInput> m_shift3Input;
	std::shared_ptr<CSwitchInput> m_shift4Input;
	std::shared_ptr<CSwitchInput> m_shiftNInput;

	// Two switch inputs for up/down gear
	std::shared_ptr<CSwitchInput> m_shiftUpInput;
	std::shared_ptr<CSwitchInput> m_shiftDownInput;

public:
	CGearShift4Input(const char *inputId, const char *inputLabel, unsigned inputGameFlags,
		std::shared_ptr<CSwitchInput> shift1Input, std::shared_ptr<CSwitchInput> shift2Input, std::shared_ptr<CSwitchInput> shift3Input, std::shared_ptr<CSwitchInput> shift4Input, std::shared_ptr<CSwitchInput> shiftNInput,
		std::shared_ptr<CSwitchInput> shiftUpInput, std::shared_ptr<CSwitchInput> shiftDownInput);

	/*
	 * Polls (updates) the input, updating its value from the switch inputs
	 */
	void Poll();
};

/*
 * Represents a lever (such as a throttle) that stays where it is put. Two switch inputs move it up and down at the
 * InputLeverSpeed rate. Its own mapping is an axis that sets the lever position directly. Of the two, the one that
 * moved last controls the lever.
 */
class CLeverInput : public CInput
{
private:
	std::shared_ptr<CSwitchInput> m_upInput;
	std::shared_ptr<CSwitchInput> m_downInput;

	// Min, rest (start) and max values
	UINT16 m_minVal;
	UINT16 m_restVal;
	UINT16 m_maxVal;

	int m_pos;          // Lever position, 0 to POS_RANGE
	int m_axisRef;      // Axis value when the switches last moved the lever
	bool m_axisActive;  // The axis controls the lever

	static constexpr int POS_RANGE = 10000;

	int ReadAxis();
	int ToPos(int val) const;
	int FromPos(int pos) const;

public:
	/*
	 * A lever that rests at its minimum takes a half axis (eg JOY1_ZAXIS_POS); one that rests between its minimum and
	 * maximum takes a full axis (eg JOY1_ZAXIS).
	 */
	CLeverInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, const char *defaultMapping,
		std::shared_ptr<CSwitchInput> upInput, std::shared_ptr<CSwitchInput> downInput,
		UINT16 minVal = 0x00, UINT16 restVal = 0x00, UINT16 maxVal = 0xFF);

	/*
	 * Polls (updates) the input, updating its value from the switch inputs and the axis
	 */
	void Poll();
};

/*
 * Represents a trigger input, with both a trigger value and an offscreen value.  If required, it can simulate pointing offscreen and pulling
 * the trigger (in that order, which lightgun games require to reload properly) just when the offscreen input is activated.  This makes
 * reloading the gun easier when playing with just the mouse for example.
 */
class CTriggerInput : public CInput
{
private:
	// Real trigger and offscreen inputs
	std::shared_ptr<CSwitchInput> m_triggerInput;
	std::shared_ptr<CSwitchInput> m_offscreenInput;
	
	// Offscreen on and off values
	UINT16 m_offVal;
	UINT16 m_onVal;

	bool m_autoTrigger;
	int m_offscreenCount;

public:
	// Offscreen value
	UINT16 offscreenValue;

	CTriggerInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, std::shared_ptr<CSwitchInput> triggerInput, std::shared_ptr<CSwitchInput> offscreenInput,
		UINT16 offVal = 0x00, UINT16 onVal = 0x01);

	void LoadFromConfig(const Util::Config::Node &config);

	void StoreToConfig(Util::Config::Node *config);

	/*
	 * Polls (updates) the input, updating its trigger value and offscreen value from the switch inputs
	 */
	void Poll();
};

#endif	// INCLUDED_INPUTTYPES_H