// SPDX-License-Identifier: GPL-3.0-or-later
#include "machine/seibu/seibu_opl_sound.h"

#include <algorithm>

#include "machine/seibu/sei80bu.h"

namespace tad::seibu {

OplSound::OplSound(const Config &config, std::span<const u8> rom, std::span<const u8> oki_rom)
    : config_(config),
      rom_(rom),
      bus_(*this),
      cpu_(bus_),
      ym_(config.z80_clock),
      oki_(config.oki_clock, config.oki_pin7_high) {
    for (u32 a = 0; a < 0x2000; ++a) {
        const u8 b = a < rom.size() ? rom[a] : 0xff;
        data_[a] = config.encrypted ? sei80bu_data(static_cast<u16>(a), b) : b;
        opcodes_[a] = config.encrypted ? sei80bu_opcode(static_cast<u16>(a), b) : b;
    }
    if (rom.size() > 0x10000) {
        for (size_t base = 0x10000; base + 0x8000 <= rom.size(); base += 0x8000) banks_.push_back(rom.subspan(base, 0x8000));
    }
    oki_.set_rom(oki_rom);
    ym_.on_irq = [this](bool state) { link_.fm_irq(state); };
    audio_.reserve(1024);
    reset();
}

void OplSound::reset() {
    ram_.fill(0);
    link_.reset();
    ym_.reset();
    oki_.reset();
    cpu_.power_on();
    cpu_.set_irq_line(false);
    bank_ = banks_.empty() ? (rom_.size() >= 0x10000 ? rom_.subspan(0x8000, 0x8000) : std::span<const u8>{})
                           : banks_[0];
    cycles_ = 0;
    ym_phase_ = 0;
    oki_phase_ = 0;
    oki_out_ = 0;
    prev_coins_ = 0;
    coin_timer_[0] = coin_timer_[1] = 0;
}

// ---------------------------------------------------------------------------
// Z80 memory map
//   0000-1fff  ROM (through the SEI80BU when encrypted)
//   2000-27ff  RAM
//   4000 reply pending, 4001 irq clear, 4002 RST10 ack, 4003 RST18 ack
//   4007       ROM bank (bit 0)
//   4008-4009  YM3812
//   4010-4011  command from the main CPU   4012 reply pending   4013 coins
//   4018-4019  reply to the main CPU       401b coin counters
//   6000       OKI MSM6295
//   8000-ffff  banked ROM
// ---------------------------------------------------------------------------

u8 OplSound::Bus::read(u16 a) {
    if (a < 0x2000) return s.data_[a];
    if (a >= 0x8000) return s.bank_.empty() ? 0xff : s.bank_[a - 0x8000];
    if (a < 0x2800) return s.ram_[a - 0x2000];
    switch (a) {
    case 0x4008:
    case 0x4009: return s.ym_.read(a & 1);
    case 0x4010:
    case 0x4011: return s.link_.soundlatch(a & 1);
    case 0x4012: return s.link_.main_data_pending();
    case 0x4013: return s.coin_port();
    case 0x6000: return s.oki_.read();
    default: return 0xff;
    }
}

u8 OplSound::Bus::fetch_opcode(u16 a) {
    if (a < 0x2000) return s.opcodes_[a];
    return read(a);
}

void OplSound::Bus::write(u16 a, u8 v) {
    if (a >= 0x2000 && a < 0x2800) {
        s.ram_[a - 0x2000] = v;
        return;
    }
    switch (a) {
    case 0x4000: s.link_.pending_write(); break;
    case 0x4001: s.link_.irq_clear(); break;
    case 0x4002: s.link_.rst10_ack(); break;
    case 0x4003: s.link_.rst18_ack(); break;
    case 0x4007:
        if (!s.banks_.empty()) s.bank_ = s.banks_[(v & 1) % s.banks_.size()];
        break;
    case 0x4008:
    case 0x4009: s.ym_.write(a & 1, v); break;
    case 0x4018:
    case 0x4019: s.link_.main_data_write(a & 1, v); break;
    case 0x401b: break;  // coin counters
    case 0x6000: s.oki_.write(v); break;
    default: break;
    }
}

u8 OplSound::coin_port() const {
    u8 v = 0;
    if (coin_timer_[0] > 0) v |= 0x01;
    if (coin_timer_[1] > 0) v |= 0x02;
    return v;
}

void OplSound::set_coins(unsigned coins) {
    for (int i = 0; i < 2; ++i) {
        const bool now = (coins >> i) & 1, before = (prev_coins_ >> i) & 1;
        if (coin_timer_[i] > 0) --coin_timer_[i];
        if (now && !before) coin_timer_[i] = 4;
    }
    prev_coins_ = coins;
}

void OplSound::run_until(s64 z80_cycle) {
    const u64 oki_period = static_cast<u64>(config_.z80_clock) * oki_.divisor();
    while (cycles_ < z80_cycle) {
        cpu_.set_irq_line(link_.irq_line());
        const int c = cpu_.step();
        cycles_ += c;
        ym_.advance(static_cast<u32>(c));
        oki_phase_ += static_cast<u64>(c) * oki_.clock();
        while (oki_phase_ >= oki_period) {
            oki_phase_ -= oki_period;
            oki_out_ = oki_.generate();
        }
        ym_phase_ += static_cast<u32>(c);
        while (ym_phase_ >= sound::Ym3812::kClocksPerSample) {
            ym_phase_ -= sound::Ym3812::kClocksPerSample;
            // Both chips at full level into the mono amplifier.
            const s32 v = ym_.generate() + oki_out_;
            audio_.push_back(static_cast<s16>(std::clamp(v, -32768, 32767)));
        }
    }
}

void OplSound::state(State &s) {
    s.tag(state_tag("SOPL"));
    cpu_.state(s);
    link_.state(s);
    ym_.state(s);
    oki_.state(s);
    s(ram_);
    // The bank as its number (-1: the region's own 8000-ffff).
    int bank = -1;
    for (size_t i = 0; i < banks_.size(); ++i)
        if (banks_[i].data() == bank_.data()) bank = static_cast<int>(i);
    s(bank);
    if (s.loading() && bank >= 0 && static_cast<size_t>(bank) < banks_.size()) bank_ = banks_[static_cast<size_t>(bank)];
    s(cycles_);
    s(ym_phase_);
    s(oki_phase_);
    if (s.loading() && (ym_phase_ >= sound::Ym3812::kClocksPerSample ||
                        oki_phase_ >= static_cast<u64>(config_.z80_clock) * oki_.divisor()))
        s.fail();
    s(oki_out_);
    s(prev_coins_);
    s(coin_timer_);
}

}  // namespace tad::seibu
