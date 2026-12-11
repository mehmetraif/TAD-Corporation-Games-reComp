// SPDX-License-Identifier: GPL-3.0-or-later
// Blood Bros. (TAD Corporation, 1990): 68000 main CPU, Seibu Sound System
// (Z80, YM3812, OKI MSM6295), Seibu CRTC with three tile layers, and the
// SEI0210 sprite generator with its multi-tile sprites.
//
// Memory maps, video layout and timings follow MAME's bloodbro.cpp
// (BSD-3-Clause, Carlos A. Lozano), seibu_crtc.cpp and
// sei021x_sei0220_spr.cpp, and the PCB notes in them; see NOTICE.
#pragma once

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "boards/bloodbro/bloodbro_game.h"
#include "boards/game.h"
#include "boards/inspect.h"
#include "boards/write_tracer.h"
#include "cpu/m68k/m68k.h"
#include "machine/seibu/seibu_opl_sound.h"
#include "romset/romset.h"

namespace tad::bloodbro {

extern const romset::SetDef kSetBloodbro, kSetBloodbroj, kSetBloodbroja, kSetBloodbrou, kSetBloodbrok;

class Video {
public:
    static constexpr int kWidth = 256;
    static constexpr int kHeight = 224;
    static constexpr int kFirstLine = 16;  // visible lines are 16..239

    void decode(std::span<const u8> chars, std::span<const u8> tiles, std::span<const u8> sprites);

    struct State {
        const u16 *bg_vram;    // 32x16 16x16 tiles: cccctttt tttttttt
        const u16 *fg_vram;    // the same; tiles from 0x1000 of the tile ROM
        const u16 *text_vram;  // 32x32 8x8 tiles
        const u16 *spriteram;  // 512 entries of 4 words
        const u16 *palette;    // 2048 entries, xBGR 4:4:4
        u16 layer_disable;     // CRTC register 1c: bit 0 bg, 1 fg, 3 text, 4 sprites
        const u16 *scroll;     // CRTC registers 20-26: bg X, bg Y, fg X, fg Y
    };
    // Draws the visible picture: kWidth x kHeight XRGB8888 pixels.
    void render(const State &state, u32 *out) const;

    // The tile banks this video decodes, for the editors.
    std::vector<GfxBank> banks() const;
    // One tile of a bank (banks()) decoded again from its region, edited.
    bool decode_tile(int bank, u32 code, std::span<const u8> region);
    u32 sprite_tiles() const { return sprite_count_; }

private:
    gfx::Layout char_layout_{};  // depends on the size of the character ROMs
    std::vector<u8> chars_, tiles_, sprites_;
    u32 char_count_ = 0, tile_count_ = 0, sprite_count_ = 0;
};

class Board final : public Game, public Inspect {
public:
    explicit Board(romset::LoadedSet &set);
    ~Board() override;

    void reset() override;
    void run_frame(const Inputs &in) override;
    const u32 *frame() const override { return frame_.data(); }
    VideoInfo video() const override;
    const std::vector<s16> &audio() const override { return sound_.audio(); }
    int audio_rate() const override { return sound_.sample_rate(); }
    const std::vector<DipSetting> &dip_settings() const override;
    u32 dips() const override { return dips_; }
    void set_dips(u32 value) override { dips_ = value & 0xffff; }
    // The high score table, kept between runs: its 160 bytes (ram::kHighScores).
    // Once a program has given it (load_nvram(), what it kept, or nothing),
    // the table it gave is put in RAM as the power-on routine has copied the
    // program's, with the HI and the top line's to match, and again after
    // a reset; save_nvram() is the table as the game has it then (until then
    // the one given). The editor gives none: its runs stay the program's.
    std::vector<u8> save_nvram() const override;
    void load_nvram(std::span<const u8> table) override;

    // Inspect: the editors' view of the board.
    Inspect *inspect() override { return this; }
    std::vector<GfxBank> gfx_banks() const override;
    std::vector<u32> palette() const override;
    void graphics_changed() override;
    void bytes_changed() override;
    bool tile_changed(int bank, u32 code) override;
    std::vector<TileLayer> tile_layers() const override;
    Cell cell(int layer, int col, int row) const override;
    void set_cell(int layer, int col, int row, const Cell &cell) override;
    std::vector<SpriteInfo> sprites() const override;
    std::vector<std::string> layers() const override;
    void set_hidden_layers(u32 mask) override { hidden_layers_ = mask; }
    void set_enemy_sprites(const std::vector<u32> &slots, bool only) override {
        sprite_slots_ = slots;
        sprite_only_ = only;
    }
    PaletteSource palette_source() const override;
    std::vector<CatalogTable> catalog_tables() const override;
    std::vector<CatalogExtra> catalog_extras() const override { return bloodbro::catalog_extras(rom(), scenes_); }
    std::vector<u16> palette_words() const override;
    RamView work_ram() const override;
    bool poke(u32 address, u8 value) override;
    PlayAids play_aids() const override;
    GameState game_state() const override;
    std::vector<LiveObject> live_objects() const override;
    std::vector<ObjectLook> object_looks(int scene) const override;
    std::vector<u32> scene_palette(int scene) const override;
    const std::vector<SceneInfo> &scenes() const override { return scenes_; }
    void set_start_scene(int scene) override { start_scene_ = scene; }
    int start_scene() const override { return start_scene_; }
    bool edit_script(int scene, const ScriptEdit &edit, u32 free_from, ScriptWrites &out,
                     std::string &error) const override;
    bool add_scene(int scene, bool empty, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::add_scene(rom(), scene, empty, free_from, out, error);
    }
    bool arrange_scenes(const std::vector<int> &order, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::arrange_scenes(rom(), order, free_from, out, error);
    }
    bool set_stage_card(int scene, bool card, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::set_stage_card(rom(), scene, card, free_from, out, error);
    }
    bool set_scene_map(int scene, int layer, u32 map, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::set_scene_map(rom(), scene, layer, map, free_from, out, error);
    }
    bool set_scene_colours(int scene, u32 colours, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::set_scene_colours(rom(), scene, colours, free_from, out, error);
    }
    bool hide_objects(int scene, const std::vector<u32> &hide, const std::vector<u32> &show, u32 free_from,
                      ScriptWrites &out, std::string &error) const override {
        return bloodbro::hide_objects(rom(), scene, hide, show, free_from, out, error);
    }
    std::vector<LivePicture> enemy_pictures() const override;
    void before_frame() override { before_ = slots_before(work_ram()); }
    std::vector<Birth> births() const override { return bloodbro::births(work_ram(), main_rom_, before_); }
    std::vector<RamName> ram_names() const override;
    bool move_tile_object(int scene, int object, int dx, int dy, std::span<const u8> program, ScriptWrites &out,
                          std::string &error) const override;
    u32 cell_address(int layer, int col, int row) const override;
    void trace_writes(u32 from, u32 to, WriteTrace fn) override;
    std::vector<SlotTable> slot_tables() const override;
    u32 points_given() const override { return 0x85c18; }
    SlotField slot_field(int table, int offset) const override;
    std::vector<SpriteInfo> frame_sprites(u32 frame, u32 attr) const override;
    u16 map_word(int, const Cell &c) const override { return static_cast<u16>(((c.colour & 15) << 12) | (c.code & 0xfff)); }
    std::vector<SoundInfo> sounds() const override;
    std::vector<SampleInfo> samples() const override;
    std::vector<s16> sample_audio(int number, int &rate) const override;
    std::unique_ptr<SoundTest> sound_test() const override;
    std::vector<DemoInfo> demos() const override { return bloodbro::demos(rom()); }
    bool edit_demos(const std::vector<DemoEdit> &demos, u32 free_from, ScriptWrites &out,
                    std::string &error) const override {
        return bloodbro::edit_demos(rom(), demos, free_from, out, error);
    }
    bool record_demo(int scene, int difficulty) override;
    int recording_demo() const override { return record_scene_; }
    std::vector<u8> recorded_demo(bool *full) const override;
    Attract attract() const override { return bloodbro::attract(rom()); }
    bool edit_attract(const Attract &flow, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::edit_attract(rom(), flow, free_from, out, error);
    }
    GameFlow game_flow() const override { return bloodbro::game_flow(rom(), scenes_); }
    HighScores high_scores() const override { return bloodbro::high_scores(rom()); }
    bool edit_high_scores(const std::vector<HighScore> &entries, ScriptWrites &out, std::string &error) const override {
        return bloodbro::edit_high_scores(rom(), entries, out, error);
    }
    std::optional<int> players() const override { return bloodbro::players(rom()); }
    bool set_players(int count, std::span<const u8> dump, u32 free_from, ScriptWrites &out,
                     std::string &error) const override {
        return bloodbro::set_players(rom(), dump, count, free_from, out, error);
    }
    std::vector<DebugTool> debug_tools() const override { return bloodbro::debug_tools(rom()); }
    bool set_debug_tools(const std::vector<bool> &on, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::set_debug_tools(rom(), on, free_from, out, error);
    }
    BonusCans bonus_cans() const override { return bloodbro::bonus_cans(rom()); }
    std::vector<BonusReward> object_drops() const override { return bloodbro::object_drops(rom()); }
    PlayerLooks player_looks(std::span<const u8> dump) const override { return bloodbro::player_looks(rom(), dump); }
    bool set_player_looks(std::span<const u8> dump, const std::vector<PlayerLook> &looks, u32 free_from, ScriptWrites &out,
                          std::string &error) const override {
        return bloodbro::set_player_looks(rom(), dump, looks, free_from, out, error);
    }
    bool set_bonus_cans(const std::vector<BonusCan> &cans, u32 free_from, ScriptWrites &out,
                        std::string &error) const override {
        return bloodbro::set_bonus_cans(rom(), cans, free_from, out, error);
    }
    std::vector<TextString> texts() const override { return bloodbro::texts(rom()); }
    std::vector<TextFont> fonts() const override {
        const std::vector<GfxBank> banks = gfx_banks();
        for (size_t i = 0; i < banks.size(); ++i)
            if (banks[i].region == "txtiles") return bloodbro::fonts(static_cast<int>(i));
        return {};
    }
    bool edit_text(u32 address, const std::vector<u8> &bytes, u32 free_from, ScriptWrites &out,
                   std::string &error) const override {
        return bloodbro::edit_text(rom(), address, bytes, free_from, out, error);
    }
    bool move_text(u32 address, int row, int column, ScriptWrites &out, std::string &error) const override {
        return bloodbro::move_text(rom(), address, row, column, out, error);
    }
    std::vector<SpriteFrame> sprite_frames() const override {
        return bloodbro::sprite_frames(rom(), video_.sprite_tiles());
    }
    std::vector<NativeRoom> native_room() const override;
    bool edit_frame(u32 number, const std::vector<FramePiece> &pieces, u32 free_from, ScriptWrites &out,
                    std::string &error) const override {
        return bloodbro::edit_frame(rom(), number, pieces, free_from, video_.sprite_tiles(), out, error);
    }
    std::vector<AnimationList> animations() const override { return bloodbro::animations(rom()); }
    bool edit_animation(int index, const std::vector<u32> &frames, int loop, ScriptWrites &out,
                        std::string &error) const override {
        return bloodbro::edit_animation(rom(), index, frames, loop, out, error);
    }
    Hud hud() const override { return bloodbro::hud(rom()); }
    bool move_hud(int part, int row, int column, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::move_hud(rom(), part, row, column, free_from, out, error);
    }
    Fades fades() const override { return bloodbro::fades(rom()); }
    bool edit_fades(const Fades &fades, u32 free_from, ScriptWrites &out, std::string &error) const override {
        return bloodbro::edit_fades(rom(), fades, free_from, out, error);
    }

    static constexpr u32 kMainClock = 10'000'000;   // 20 MHz / 2
    static constexpr u32 kSoundClock = 3'579'545;   // 7.15909 MHz / 2: Z80, YM3812
    static constexpr u32 kOkiClock = 1'000'000;     // 12 MHz / 12
    static constexpr double kRefresh = 59.39;
    static constexpr int kLinesPerFrame = 256;
    static constexpr int kVblankLine = 240;

    // Native mode's six players: three pairs share the RAM the program keeps
    // its two players in (kPairRam in bloodbro.cpp). A word written to 0e0010
    // picks the pair the RAM holds (0-2), the others kept aside; reading it
    // gives the pair. The sticks and Starts read are the pair's players'.
    static constexpr int kPairs = 3;
    // With four or six players the play loop runs each pair's players, and
    // with three pairs in, most scenes take more than the frame the PCB's
    // 10 MHz gives (1-2, 1-3, 2-1, 2-3 to 3-2, 4-1, 4-2 and 5-1 miss a third
    // to half of their frames). So in native mode what the 68000 runs while
    // pair 1 or 2 is picked, and the code native mode adds (from
    // kNativeProgram), take no time (main_cycles()): only the PCB's program
    // for pair 0 does, at the PCB's 10 MHz, and the game misses about the
    // frames a game of two misses on the PCB, at any number of players (the
    // game's counts are of the loop's turns, so a faster clock would hurry it).
    static constexpr u32 kPairPort = 0xe0010;
    // Read: bit 8 + pair, that pair has something going (a player or a shot,
    // or a name to enter), and bit 15 if pair 1 or 2 has; bit 2 x pair + n,
    // its player n+1 is in (080058).
    static constexpr u32 kPairsInPort = 0xe0012;
    static constexpr size_t kPairWords = 0x6d6;
    // Each pair's 080000-081fff also shows at 0b0000 + pair x 2000, picked
    // or not: where the program can point at a player of another pair.
    static constexpr u32 kPairWindow = 0xb0000, kPairWindowSize = 0x2000;


protected:
    bool has_state() const override { return true; }
    void state(State &s) override;

private:
    const romset::LoadedSet *set_;  // the ROMs, for decoding edited graphics again
    struct MainBus final : m68k::Bus {
        Board &b;
        explicit MainBus(Board &board) : b(board) {}
        u8 read8(u32 a) override;
        u16 read16(u32 a) override;
        u16 fetch16(u32 a) override;
        void write8(u32 a, u8 v) override;
        void write16(u32 a, u16 v) override;
        int irq_acknowledge(int level) override;
        u16 word(u32 a);
    };

    std::unique_ptr<WriteTracer> trace_;  // while tracing writes

    u16 input_word(u32 a) const;
    void sync_sound() { sound_.sync(main_cycles(), kMainClock); }
    bool native() const { return main_rom_.size() > kNativeProgram; }

    void select_pair(int pair);
    u16 &pair_word(u32 window);  // a word of a pair's window
    u16 pairs_in() const;
    void swap_pair(std::array<u16, kPairWords> &aside, bool out);
    s32 pair_ = 0;
    std::array<std::array<u16, kPairWords>, kPairs> pair_ram_{};

    // The program ROM as the 68000 reads it: the set's, or while a demo is
    // recorded (record_demo()), a copy of it with record_patches().
    std::span<const u8> main_rom_;
    std::vector<u8> record_rom_;
    // The set's, as the editor changes it (what its edits are made on).
    std::span<const u8> rom() const { return set_->region("maincpu"); }
    int record_scene_ = -1, record_difficulty_ = 0;
    void use_program();  // main_rom_ as it should be, and the code run for it
    MainBus main_bus_;
    m68k::Cpu main_;
    seibu::OplSound sound_;
    Video video_;

    // 080000-08ffff: work RAM, with the sprite list, tile layers and palette
    // at fixed places in it.
    std::array<u16, 0x8000> ram_{};
    std::array<u16, 0x28> crtc_{};  // 0c0000-0c004f

    // The high score table kept between runs (load_nvram()): kept_ once a
    // program asks, the table to put in RAM (none: the program's), and
    // whether it is there.
    bool keep_scores_ = false, scores_in_ram_ = false;
    std::vector<u8> scores_;
    void keep_scores();  // after each frame
    void rank_scores();  // before each frame's interrupt: Allow Continue at No ranks a score too
    bool unranked_ = false;  // the program's continue screens skip the score's record at No
    u8 ram_byte(u32 a) const { return static_cast<u8>(ram_[(a - 0x80000) >> 1] >> (a & 1 ? 0 : 8)); }
    void set_ram_byte(u32 a, u8 v) {
        u16 &w = ram_[(a - 0x80000) >> 1];
        w = a & 1 ? static_cast<u16>((w & 0xff00) | v) : static_cast<u16>((w & 0x00ff) | v << 8);
    }

    // The 68000's cycle count at reset, plus the cycles that took no time.
    u64 main_base_ = 0;
    // Pair 1 or 2 picked, or the code native mode adds running (in_added_,
    // seen by MainBus::fetch16(); not while code generated from the ROM is
    // attached, free_code_): the cycles run take no time, main_cycles()
    // stands still from free_since_ (free_).
    bool free_ = false;
    u64 free_since_ = 0;
    bool free_code_ = false;
    bool in_added_ = false;
    void set_free(bool free);
    // The frame's wait (000988: btst #7,$8004c; beq back) till the vblank
    // interrupt sets the bit: its turns read RAM that nothing else changes,
    // so while no interrupt is held they're passed by whole turns
    // (skip_wait(), with the cycles they take), as if run. 0: not found.
    u32 wait_loop_ = 0;
    s64 wait_turn_ = 0;  // a turn's cycles, once one has run
    void skip_wait(s64 cycles);
    void program_changed();  // wait_loop_ and free_code_ for main_rom_
    // The 68000's time since reset, in its cycles at the PCB's clock, but for
    // those that took none; during an instruction, before it.
    s64 main_cycles() const { return static_cast<s64>((free_ ? free_since_ : main_.total_cycles()) - main_base_); }
    s64 lines_ = 0;

    u32 dips_ = 0xffff;
    Inputs in_{};

    u32 hidden_layers_ = 0;  // the editor's: bit n hides layer n
    // The editor's (set_enemy_sprites()): the enemies whose sprites are drawn
    // alone (sprite_only_) or not drawn, and the sprite list drawn with that.
    std::vector<u32> sprite_slots_;
    bool sprite_only_ = false;
    std::vector<u16> enemy_sprites() const;
    std::vector<SceneInfo> scenes_;  // found in the program ROM
    u32 frames_ = 0, frames_alt_ = 0;  // the animation frame tables, found there too
    int start_scene_ = 0;            // the editor's: where new games begin
    SlotsBefore before_;             // the enemies as the frame running began (births())
    std::vector<u32> frame_;
};

std::unique_ptr<Game> create(romset::LoadedSet &set, std::string &error);

}  // namespace tad::bloodbro
