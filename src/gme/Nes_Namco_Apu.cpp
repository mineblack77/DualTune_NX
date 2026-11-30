// Nes_Snd_Emu 0.1.8. http://www.slack.net/~ant/

#include "Nes_Namco_Apu.h"

/* Copyright (C) 2003-2006 Shay Green. This module is free software; you
can redistribute it and/or modify it under the terms of the GNU Lesser
General Public License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version. This
module is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for more
details. You should have received a copy of the GNU Lesser General Public
License along with this module; if not, write to the Free Software Foundation,
Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA */

#include "blargg_source.h"

Nes_Namco_Apu::Nes_Namco_Apu()
{
	base_volume = 1.0;
	for ( int i = 0; i < osc_count; i++ )
		voice_gains [i] = 1.0;
	output( NULL );
	volume( 1.0 );
	reset();
}

void Nes_Namco_Apu::reset()
{
	last_time = 0;
	addr_reg = 0;
	
	int i;
	for ( i = 0; i < reg_count; i++ )
		reg [i] = 0;
	
	for ( i = 0; i < osc_count; i++ )
	{
		Namco_Osc& osc = oscs [i];
		osc.delay = 0;
		osc.last_amp = 0;
		osc.wave_pos = 0;
	}
}

void Nes_Namco_Apu::output( Blip_Buffer* buf )
{
	for ( int i = 0; i < osc_count; i++ )
		osc_output( i, buf );
}

/*
void Nes_Namco_Apu::reflect_state( Tagged_Data& data )
{
	reflect_int16( data, BLARGG_4CHAR('A','D','D','R'), &addr_reg );
	
	static const char hex [17] = "0123456789ABCDEF";
	int i;
	for ( i = 0; i < reg_count; i++ )
		reflect_int16( data, 'RG\0\0' + hex [i >> 4] * 0x100 + hex [i & 15], &reg [i] );
	
	for ( i = 0; i < osc_count; i++ )
	{
		reflect_int32( data, BLARGG_4CHAR('D','L','Y','0') + i, &oscs [i].delay );
		reflect_int16( data, BLARGG_4CHAR('P','O','S','0') + i, &oscs [i].wave_pos );
	}
}
*/

void Nes_Namco_Apu::end_frame( blip_time_t time )
{
	if ( time > last_time )
		run_until( time );
	
	assert( last_time >= time );
	last_time -= time;
}

void Nes_Namco_Apu::run_until( blip_time_t nes_end_time )
{
	int active_oscs = (reg [0x7F] >> 4 & 7) + 1;
	blip_time_t step = 15 * active_oscs;
	for ( int i = 0; i < osc_count; i++ )
	{
		Namco_Osc& osc = oscs [i];
		Blip_Buffer* output = osc.output;
		if ( !output )
			continue;
		output->set_modified();

		if ( i < osc_count - active_oscs )
		{
			if ( osc.last_amp )
			{
				synths [i].offset( last_time, -osc.last_amp, output );
				osc.last_amp = 0;
			}
			osc.delay = 0;
			continue;
		}

		blip_time_t time = last_time + osc.delay;
		if ( time < nes_end_time )
		{
			uint8_t* osc_reg = &reg [i * 8 + 0x40];
			uint32_t freq = ((uint32_t)(osc_reg [4] & 3) << 16) |
			                ((uint32_t)osc_reg [2] << 8) | osc_reg [0];
			uint32_t phase = ((uint32_t)osc_reg [5] << 16) |
			                 ((uint32_t)osc_reg [3] << 8) | osc_reg [1];
			uint32_t wave_size = 256u - (osc_reg [4] & 0xFCu);
			uint32_t phase_max = wave_size << 16;
			int volume = osc_reg [7] & 15;
			int wave_off = osc_reg [6];
			int last_amp = osc.last_amp;

			do
			{
				phase += freq;
				if ( phase >= phase_max )
					phase %= phase_max;

				int addr = ((int)(phase >> 16) + wave_off) & 0xFF;
				int raw_s = (reg [addr >> 1] >> ((addr & 1) << 2)) & 15;
				int sample = (raw_s - 8) * volume;

				int delta = sample - last_amp;
				if ( delta )
				{
					last_amp = sample;
					synths [i].offset( time, delta, output );
				}

				time += step;
			}
			while ( time < nes_end_time );

			osc_reg [1] = (uint8_t)(phase & 0xFF);
			osc_reg [3] = (uint8_t)((phase >> 8) & 0xFF);
			osc_reg [5] = (uint8_t)((phase >> 16) & 0xFF);
			osc.last_amp = (short)last_amp;
		}
		osc.delay = time - nes_end_time;
	}

	last_time = nes_end_time;
}

