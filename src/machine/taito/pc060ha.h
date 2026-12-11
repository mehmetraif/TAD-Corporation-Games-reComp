// SPDX-License-Identifier: GPL-3.0-or-later
// Taito PC060HA "CIU": the sound communication chip between a main CPU
// (master) and the sound CPU (slave). Four nibble ports each way, selected by
// a mode register on each side, with "full" flags, an NMI to the slave when
// the master fills a port pair, and the slave's reset line. Behaviour follows
// MAME's taitosnd.cpp (BSD-3-Clause, Philip Bennett); see NOTICE.
#pragma once

#include "common/state.h"
#include "common/types.h"

namespace tad::taito {

class Pc060ha {
public:
    void reset() {
        main_mode_ = sub_mode_ = 0;
        status_ = 0;
        nmi_enabled_ = false;
        slave_reset_ = false;
        for (int i = 0; i < 4; ++i) to_slave_[i] = to_master_[i] = 0;
    }

    // Master side.
    void master_port_write(u8 data) { main_mode_ = data & 0x0f; }
    void master_comm_write(u8 data);
    u8 master_comm_read();

    // Slave side.
    void slave_port_write(u8 data) { sub_mode_ = data & 0x0f; }
    void slave_comm_write(u8 data);
    u8 slave_comm_read();

    // The slave's NMI input (level; the Z80 takes it on the rising edge).
    bool nmi_line() const { return nmi_enabled_ && (status_ & (kPort01Full | kPort23Full)); }
    // The slave's reset input, written by the master through mode 4.
    bool slave_reset() const { return slave_reset_; }

    void state(State &s) {
        s.tag(state_tag("060H"));
        s(main_mode_);
        s(sub_mode_);
        s(status_);
        s(nmi_enabled_);
        s(slave_reset_);
        s(to_slave_);
        s(to_master_);
    }

private:
    static constexpr u8 kPort01Full = 0x01, kPort23Full = 0x02;              // master -> slave
    static constexpr u8 kPort01FullMaster = 0x04, kPort23FullMaster = 0x08;  // slave -> master

    u8 main_mode_ = 0, sub_mode_ = 0;
    u8 status_ = 0;
    bool nmi_enabled_ = false;
    bool slave_reset_ = false;
    u8 to_slave_[4] = {}, to_master_[4] = {};
};

inline void Pc060ha::master_comm_write(u8 data) {
    data &= 0x0f;
    switch (main_mode_) {
    case 0:
    case 2: to_slave_[main_mode_++] = data; break;
    case 1:
        to_slave_[main_mode_++] = data;
        status_ |= kPort01Full;
        break;
    case 3:
        to_slave_[main_mode_++] = data;
        status_ |= kPort23Full;
        break;
    case 4: slave_reset_ = data != 0; break;
    default: break;
    }
}

inline u8 Pc060ha::master_comm_read() {
    switch (main_mode_) {
    case 0:
    case 2: return to_master_[main_mode_++];
    case 1:
        status_ &= ~kPort01FullMaster;
        return to_master_[main_mode_++];
    case 3:
        status_ &= ~kPort23FullMaster;
        return to_master_[main_mode_++];
    case 4: return status_;
    default: return 0;
    }
}

inline void Pc060ha::slave_comm_write(u8 data) {
    data &= 0x0f;
    switch (sub_mode_) {
    case 0:
    case 2: to_master_[sub_mode_++] = data; break;
    case 1:
        to_master_[sub_mode_++] = data;
        status_ |= kPort01FullMaster;
        break;
    case 3:
        to_master_[sub_mode_++] = data;
        status_ |= kPort23FullMaster;
        break;
    case 5: nmi_enabled_ = false; break;
    case 6: nmi_enabled_ = true; break;
    default: break;
    }
}

inline u8 Pc060ha::slave_comm_read() {
    switch (sub_mode_) {
    case 0:
    case 2: return to_slave_[sub_mode_++];
    case 1:
        status_ &= ~kPort01Full;
        return to_slave_[sub_mode_++];
    case 3:
        status_ &= ~kPort23Full;
        return to_slave_[sub_mode_++];
    case 4: return status_;
    default: return 0;
    }
}

}  // namespace tad::taito
