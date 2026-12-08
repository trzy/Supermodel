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
 * InputTypes.cpp
 *
 * The different input subclasses.  They are grouped together here as they are 
 * all very simple classes.
 */

#include "InputTypes.h"

#include "InputSystem.h"
#include "Supermodel.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

/*
 * CSwitchInput
 */
CSwitchInput::CSwitchInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, const char *defaultMapping, UINT16 offVal, UINT16 onVal) : 
	CInput(inputId, inputLabel, INPUT_FLAGS_SWITCH, inputGameFlags, defaultMapping), m_offVal(offVal), m_onVal(onVal)
{
	//
}

void CSwitchInput::Poll()
{
	prevValue = value;

	bool boolValue = !!value;
	if (m_source != NULL && m_source->GetValueAsSwitch(boolValue))
		value = (boolValue ? m_onVal : m_offVal);
	else
		value = m_offVal;
}

bool CSwitchInput::Pressed() const
{
	return prevValue == m_offVal && value == m_onVal;
}

bool CSwitchInput::Released() const
{
	return prevValue == m_onVal && value == m_offVal;
}

/*
 * CAnalogInput
 */
CAnalogInput::CAnalogInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, const char *defaultMapping, UINT16 minVal, UINT16 maxVal) : 
	CInput(inputId, inputLabel, INPUT_FLAGS_ANALOG, inputGameFlags, defaultMapping, minVal), m_minVal(minVal), m_maxVal(maxVal) 
{
	//
}

void CAnalogInput::Poll()
{
	prevValue = value;

	if (m_source == NULL)
	{
		value = m_minVal;
		return;
	}
	int intValue = value;
	if (m_source->GetValueAsAnalog(intValue, m_minVal, m_minVal, m_maxVal))
		value = intValue;
	else
		value = m_minVal;
}

bool CAnalogInput::HasValue() const
{
	return value > m_minVal;
}

double CAnalogInput::ValueAsFraction() const
{
	double frac = (double)(value - m_minVal)/(double)(m_maxVal - m_minVal);
	return (frac >= 0.0 ? frac : -frac);
}

/*
 * CAxisInput
 */
CAxisInput::CAxisInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, const char *defaultMapping, 
	std::shared_ptr<CAnalogInput> negInput, std::shared_ptr<CAnalogInput> posInput,	UINT16 minVal, UINT16 offVal, UINT16 maxVal) :
	CInput(inputId, inputLabel, INPUT_FLAGS_AXIS, inputGameFlags, defaultMapping, offVal), m_negInput(negInput), m_posInput(posInput), 
		m_minVal(minVal), m_offVal(offVal), m_maxVal(maxVal)
{
	//
}

void CAxisInput::Poll()
{
	prevValue = value;

	// Try getting value from analog inputs that represent negative and positive range of the axis first and then try the default input source
	int intValue = value;
	if ((m_negInput != NULL && m_negInput->HasValue()) || (m_posInput != NULL && m_posInput->HasValue()))
	{
		if (m_maxVal > m_minVal)
		{
			value = m_offVal;
			if (m_posInput != NULL) value += (int)(m_posInput->ValueAsFraction() * (double)(m_maxVal - m_offVal));
			if (m_negInput != NULL) value -= (int)(m_negInput->ValueAsFraction() * (double)(m_offVal - m_minVal));
		}
		else
		{ 
			value = m_offVal;
			if (m_posInput != NULL) value -= (int)(m_posInput->ValueAsFraction() * (double)(m_offVal - m_maxVal));
			if (m_negInput != NULL) value += (int)(m_negInput->ValueAsFraction() * (double)(m_minVal - m_offVal));
		}
	}
	else if (m_source != NULL && m_source->GetValueAsAnalog(intValue, m_minVal, m_offVal, m_maxVal))
		value = intValue;
	else 
		value = m_offVal;
}

bool CAxisInput::HasValue() const
{
	return value != m_offVal;
}

double CAxisInput::ValueAsFraction() const
{
	double frac = (double)(value - m_minVal)/(double)(m_maxVal - m_minVal);
	return (frac >= 0.0 ? frac : -frac);
}

/*
 * CGearShift4Input
 */
CGearShift4Input::CGearShift4Input(const char *inputId, const char *inputLabel, unsigned inputGameFlags,
	std::shared_ptr<CSwitchInput> shift1Input, std::shared_ptr<CSwitchInput> shift2Input, std::shared_ptr<CSwitchInput> shift3Input, std::shared_ptr<CSwitchInput> shift4Input, std::shared_ptr<CSwitchInput> shiftNInput,
	std::shared_ptr<CSwitchInput> shiftUpInput, std::shared_ptr<CSwitchInput> shiftDownInput) :
	CInput(inputId, inputLabel, INPUT_FLAGS_VIRTUAL, inputGameFlags),
		m_shift1Input(shift1Input), m_shift2Input(shift2Input), m_shift3Input(shift3Input), m_shift4Input(shift4Input), m_shiftNInput(shiftNInput),
		m_shiftUpInput(shiftUpInput), m_shiftDownInput(shiftDownInput)
{
	// Initialize to gear 1
	prevValue = value = 1;
}

void CGearShift4Input::Poll()
{
	prevValue = value;

	// Gears (values 1-4) are set by pressing a button (lower gears have priority) and "stick" until a shift to another gear is made.
	// Neutral is selected by pressing the neutral gear button. It means all gears are released (value 0).
	if		(m_shiftNInput->Pressed()) value = 0;
	else if (m_shift1Input->Pressed()) value = 1;
	else if (m_shift2Input->Pressed()) value = 2;
	else if (m_shift3Input->Pressed()) value = 3;
	else if (m_shift4Input->Pressed()) value = 4;

	// Also the shift up/down controls can increase/decrease the gears too
	if      (m_shiftUpInput->Pressed())   value = CInputSource::Clamp(value + 1, 0, 4);
	else if (m_shiftDownInput->Pressed()) value = CInputSource::Clamp(value - 1, 0, 4);
}

/*
 * CLeverInput
 */
CLeverInput::CLeverInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags, const char *defaultMapping,
	std::shared_ptr<CSwitchInput> upInput, std::shared_ptr<CSwitchInput> downInput, UINT16 minVal, UINT16 restVal, UINT16 maxVal) :
	CInput(inputId, inputLabel, restVal > minVal ? INPUT_FLAGS_AXIS : INPUT_FLAGS_ANALOG, inputGameFlags, defaultMapping, restVal),
	m_upInput(upInput), m_downInput(downInput), m_minVal(minVal), m_restVal(restVal), m_maxVal(maxVal),
	m_pos(0), m_axisRef(restVal), m_axisActive(false)
{
	m_pos = ToPos(restVal);
}

// Rounds, so that a value converts to a position and back without change
int CLeverInput::ToPos(int val) const
{
	val = CInputSource::Clamp(val, m_minVal, m_maxVal);
	return (int)std::lround((double)(val - m_minVal) * POS_RANGE / (m_maxVal - m_minVal));
}

int CLeverInput::FromPos(int pos) const
{
	return m_minVal + (int)std::lround((double)pos * (m_maxVal - m_minVal) / POS_RANGE);
}

int CLeverInput::ReadAxis()
{
	int axisVal = m_restVal;
	if (m_source != NULL && !m_source->GetValueAsAnalog(axisVal, m_minVal, m_restVal, m_maxVal))
		axisVal = m_restVal;
	return axisVal;
}

void CLeverInput::Poll()
{
	prevValue = value;

	int axisVal = ReadAxis();
	bool up = m_upInput && m_upInput->value;
	bool down = m_downInput && m_downInput->value;
	if (up || down)
	{
		float speed = GetInputSystem() ? GetInputSystem()->GetLeverSpeed() : DEFAULT_LEVER_SPEED;
		int step = std::max(1, (int)std::lround(speed * POS_RANGE / 100.0f));
		if (up)   m_pos += step;
		if (down) m_pos -= step;
		m_pos = CInputSource::Clamp(m_pos, 0, POS_RANGE);
		m_axisActive = false;
		m_axisRef = axisVal;
	}
	else
	{
		// The axis takes control only when it moves clearly (not on noise); after that it follows every change
		int threshold = std::max(1, (m_maxVal - m_minVal) / 64);
		if (m_axisActive || std::abs(axisVal - m_axisRef) > threshold)
		{
			m_axisActive = true;
			m_pos = ToPos(axisVal);
		}
	}
	value = FromPos(m_pos);
}

CTriggerInput::CTriggerInput(const char *inputId, const char *inputLabel, unsigned inputGameFlags,
	std::shared_ptr<CSwitchInput> triggerInput, std::shared_ptr<CSwitchInput> offscreenInput, UINT16 offVal, UINT16 onVal) :
	CInput(inputId, inputLabel, INPUT_FLAGS_VIRTUAL, inputGameFlags),
	m_triggerInput(triggerInput), m_offscreenInput(offscreenInput), m_offVal(offVal), m_onVal(onVal), m_autoTrigger(false), m_offscreenCount(0), offscreenValue(0)
{
	//
}

void CTriggerInput::LoadFromConfig(const Util::Config::Node &config)
{
  std::string key("Input");
  key.append(id);
  auto *node = config.TryGet(key);
  if (node)
    m_autoTrigger = !!node->ValueAs<unsigned>();
}

void CTriggerInput::StoreToConfig(Util::Config::Node *config)
{
  std::string key("Input");
  key.append(id);
  config->Set(key, (unsigned) m_autoTrigger);
}

void CTriggerInput::Poll()
{
	prevValue = value;

	// See if auto-trigger on reload is enabled
	if (m_autoTrigger)
	{
		// If so, when offscreen activated simulate triggered being pressed a short while afterwards
		if (m_offscreenCount > 0)
		{
			value = m_offscreenCount < 5;
			offscreenValue = m_onVal;
			m_offscreenCount--;
		}
		else
		{
			value = m_triggerInput->value;
			if (m_offscreenInput->Pressed())
			{
				offscreenValue = m_onVal;
				m_offscreenCount = 10;
			}
			else
				offscreenValue = m_offVal;
		}
	}
	else
	{
		// Otherwise if disabled, just take raw values from inputs
		value = m_triggerInput->value;
		offscreenValue = m_offscreenInput->value;
	}
}
