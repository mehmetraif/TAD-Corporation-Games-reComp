// SPDX-License-Identifier: GPL-3.0-or-later
// SEI80BU: Seibu's decryptor for the sound Z80's ROM. Opcode fetches (M1)
// and data reads are decrypted differently. The bit formulas come from MAME's
// sei80bu.cpp (BSD-3-Clause, Bryan McPhail and R. Belmont); see NOTICE.
#pragma once

#include "common/types.h"

namespace tad::seibu {

u8 sei80bu_data(u16 address, u8 encrypted);
u8 sei80bu_opcode(u16 address, u8 encrypted);

}  // namespace tad::seibu
