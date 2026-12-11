// SPDX-License-Identifier: GPL-3.0-or-later
// tadedit: plays a game and edits its graphics while it runs.
//
// The tiles are edited in the ROM regions as the board decodes them; the
// game shows every change at once. Saving writes a patch (.tadpatch) that the
// programs apply with --patch, or the ROM files themselves (for EPROMs).
// Tilemap edits change video RAM only: the game redraws over them.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "boards/games.h"
#include "editor/catalog.h"
#include "editor/document.h"
#include "editor/picture.h"
#include "editor/scene_trace.h"
#include "editor/tile_trace.h"
#include "editor/sounds.h"
#include "editor/texts.h"
#include "editor/timeline.h"
#include "frontend/console.h"
#include "frontend/controls.h"
#include "frontend/options.h"
#include "frontend/pads.h"
#include "frontend/png.h"
#include "imgui.h"
#include "imgui_internal.h"  // the windows, for a script's "windows" dump
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

using namespace tad;
using namespace tad::frontend;
using namespace tad::editor;

namespace fs = std::filesystem;

// Droid Sans, built in (tadedit_font.cpp, made by CMake).
extern const unsigned char kExtraFont[];
extern const std::size_t kExtraFontSize;

namespace {

// An item's tooltip, as ImGui::SetItemTooltip() has it, with its lines
// wrapped: a long one is no wider than about 110 letters (the lines broken
// by hand are shorter, and stay as they are).
static void item_tooltip(const char *fmt, ...) IM_FMTARGS(1);
static void item_tooltip(const char *fmt, ...) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    if (!ImGui::BeginTooltipEx(ImGuiTooltipFlags_OverridePrevious, ImGuiWindowFlags_None)) return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 60);
    va_list args;
    va_start(args, fmt);
    ImGui::TextV(fmt, args);
    va_end(args);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// The game's keys while its window has the focus (as tadrecomp's defaults).
const std::pair<const char *, SDL_Scancode> kKeys[] = {
    {"p1_up", SDL_SCANCODE_UP},      {"p1_down", SDL_SCANCODE_DOWN}, {"p1_left", SDL_SCANCODE_LEFT},
    {"p1_right", SDL_SCANCODE_RIGHT}, {"p1_b1", SDL_SCANCODE_LCTRL}, {"p1_b1", SDL_SCANCODE_Z},
    {"p1_b2", SDL_SCANCODE_LALT},    {"p1_b2", SDL_SCANCODE_X},      {"p1_b3", SDL_SCANCODE_SPACE},
    {"p1_b3", SDL_SCANCODE_C},       {"start1", SDL_SCANCODE_1},     {"coin1", SDL_SCANCODE_5},
    {"start2", SDL_SCANCODE_2},      {"coin2", SDL_SCANCODE_6},      {"service", SDL_SCANCODE_9},
};

constexpr u32 kBackdrop = 0xff302030;  // behind transparent pens

// The Game window shows this much past each edge of the picture (a part of
// its size), where enemies come in from outside it: more at the sides,
// where most do.
constexpr float kGameMarginX = 0.20f, kGameMarginY = 0.10f;
// The game's pixels shown past the picture's edges: [-x, width + x).
int margin_x(const VideoInfo &v) { return static_cast<int>(v.width * kGameMarginX); }
int margin_y(const VideoInfo &v) { return static_cast<int>(v.height * kGameMarginY); }

// A new game at a scene (Blood Bros.'s Scenes window): a coin and start as a
// player would put them in after reset, and how long after the start the
// scene may take to come.
constexpr int kSceneCoinAt = 60, kSceneStartAt = 200, kSceneWithin = 1200;
// A scene is shown once its intro is over (GameState::intro: the stage's
// card, the fade in from black, the scene's name on the picture) and
// kSceneSettle frames on, as the text on the picture is put right (the
// scores come, the name goes) and shows. A board that can't tell: once its
// colours are in, as its enemy script begins the palette fades in; one
// whose palette doesn't fade within kSceneFadeFrom frames of the script's
// start is shown as it begins.
constexpr int kSceneSettle = 2;
constexpr int kSceneFadeFrom = 30;

// A list's row number (1, 2, 3...), in a column of its own.
void index_cell(size_t i) {
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%zu", i + 1);
}

ImU32 im_colour(u32 argb) {
    return IM_COL32((argb >> 16) & 0xff, (argb >> 8) & 0xff, argb & 0xff, 0xff);
}

// An SDL texture for a picture the UI draws.
// The game's pictures and the tiles are pixel art: draw them with nearest
// sampling, not the backend's default linear sampling, which blurs them.
void add_pixels(ImDrawList *dl, ImTextureID tex, ImVec2 a, ImVec2 b) {
    const ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
    if (pio.DrawCallback_SetSamplerNearest) dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    dl->AddImage(tex, a, b);
    if (pio.DrawCallback_SetSamplerLinear) dl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
}

class Texture {
public:
    explicit Texture(SDL_PixelFormat format = SDL_PIXELFORMAT_ARGB8888) : format_(format) {}
    ~Texture() {
        if (tex_) SDL_DestroyTexture(tex_);
    }
    Texture(const Texture &) = delete;
    Texture &operator=(const Texture &) = delete;

    void update(SDL_Renderer *r, int w, int h, const u32 *pixels) {
        if (w <= 0 || h <= 0) return;
        if (!tex_ || w != w_ || h != h_) {
            if (tex_) SDL_DestroyTexture(tex_);
            tex_ = SDL_CreateTexture(r, format_, SDL_TEXTUREACCESS_STREAMING, w, h);
            if (!tex_) return;
            SDL_SetTextureScaleMode(tex_, SDL_SCALEMODE_NEAREST);
            SDL_SetTextureBlendMode(tex_, SDL_BLENDMODE_BLEND);
            w_ = w;
            h_ = h;
        }
        SDL_UpdateTexture(tex_, nullptr, pixels, w * 4);
    }
    ImTextureID id() const { return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(tex_)); }
    explicit operator bool() const { return tex_ != nullptr; }

private:
    SDL_PixelFormat format_;
    SDL_Texture *tex_ = nullptr;
    int w_ = 0, h_ = 0;
};

// The map of a tilemap layer that a scene puts on screen, in the program
// ROM: its own, or, when it has none, the one an earlier scene left there.
// `owner` is the scene the map is from, `last` the last scene that keeps it
// on screen; null: no scene map for the layer.
const SceneMap *scene_map(const std::vector<SceneInfo> &scenes, int scene, int layer, int *owner, int *last) {
    const auto own = [&](int i) -> const SceneMap * {
        for (const SceneMap &m : scenes[static_cast<size_t>(i)].maps)
            if (m.layer == layer) return &m;
        return nullptr;
    };
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) return nullptr;
    int o = scene;
    while (o >= 0 && !own(o)) --o;
    if (o < 0) return nullptr;
    int l = scene;
    while (l + 1 < static_cast<int>(scenes.size()) && !own(l + 1)) ++l;
    *owner = o;
    *last = l;
    return own(o);
}

enum class PathAction {
    None,
    SavePatch,
    ExportRoms,
    SaveRomZip,
    ExportPng,
    ImportPng,
    ExportSheet,
    ImportSheet,
    ExportSprites,
    ImportSprites,
    ExportGif,
    ExportWav,
    ExportPalette,
    ImportPalette,
    SaveTimeline,
    LoadTimeline,
    OpenRoms,
    OpenPatch
};

// Where a set's files of the editor's are kept when no path is given (its
// patch, its timeline): --saves, else beside the ROMs.
fs::path work_dir_of(const Options &o) {
    if (!o.saves.empty()) return o.saves;
    std::error_code ec;
    if (fs::is_directory(o.roms, ec)) return o.roms;
    return o.roms.has_parent_path() ? o.roms.parent_path() : fs::path(".");
}

// What changes at frame f of a timeline: "coin1 down, p1_b1 up".
std::string changes_at(const Timeline &t, int f) {
    const Inputs before = t.inputs(f - 1), now = t.inputs(f);
    std::string out;
    for (const Lane &lane : kLanes) {
        if (held(before, lane) == held(now, lane)) continue;
        if (!out.empty()) out += ", ";
        out += std::string(lane.name) + (held(now, lane) ? " down" : " up");
    }
    return out;
}

// Frames as the time since reset: "1:02.35".
std::string frame_time(int f, double hz) {
    const double s = f / hz;
    const int m = static_cast<int>(s / 60);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d:%05.2f", m, s - m * 60.0);
    return buf;
}

// Lanes by kind: coins, starts, the stick, buttons, service.
ImU32 lane_colour(const Lane &lane) {
    const std::string n = lane.name;
    if (n.starts_with("coin")) return IM_COL32(230, 180, 40, 255);
    if (n.starts_with("start")) return IM_COL32(80, 200, 100, 255);
    if (n.find("_b") != std::string::npos) return IM_COL32(230, 90, 150, 255);
    if (n == "service") return IM_COL32(160, 160, 160, 255);
    return IM_COL32(90, 150, 240, 255);
}

// The place `names` has for `address` (memory_window()).
const RamName *ram_name_of(const std::vector<RamName> &names, u32 address);

// The editor's window, its renderer and Dear ImGui: the same for every set
// opened in it, and before any is.
class Shell {
public:
    ~Shell();
    bool init(const Options &o, std::string &error);
    // Without a set: a menu and a page to open one (a zip or a folder, by
    // its path, a file dialog, or dropped on the window). Gives the path
    // picked; none: the window closed. `why`: the last one that didn't open.
    std::optional<fs::path> run_empty(const std::string &why, int frames, const fs::path &screenshot);
    void screenshot(const fs::path &path);

    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    float scale = 1.0f;

    // A file dialog's answer, from its thread.
    std::mutex dialog_mutex;
    std::optional<std::string> dialog_result;
    bool dialog_failed = false;  // the system opened no file chooser
    void open_dialog(bool folder, const std::string &where);

private:
    std::string ini_path_;
    char path_buf_[1024] = {};
};

const char *const kSourceUrl = "https://github.com/mehmetraif/TAD-Corporation-Games-reComp";

// The About menu, last on the menu bar: what the program is, its version
// and licence, where its source is; and the set open, if any.
void about_menu(const romset::SetDef *set) {
    if (!ImGui::BeginMenu("About")) return;
    ImGui::Text("TAD reComp editor %s", TADRECOMP_VERSION);
    ImGui::TextDisabled("Plays TAD Corporation's arcade games (Cabal, Toki, Blood Bros., Exzisus)\n"
                        "natively from your own ROM dumps, and edits their graphics, scenes,\n"
                        "enemies and sounds while they run. No ROMs come with it.");
    ImGui::Separator();
    if (set) ImGui::Text("Open: %s (%s)", set->title, set->name);
    else ImGui::TextDisabled("No ROM set open: File > Open ROM...");
    ImGui::TextDisabled("It plays %zu sets of them (tadedit --list names them).", all_sets().size());
    ImGui::Separator();
    ImGui::TextDisabled("Free software: GPL-3.0-or-later (see LICENSE and NOTICE).");
    const int sdl = SDL_GetVersion();
    ImGui::TextDisabled("SDL %d.%d.%d, Dear ImGui %s", SDL_VERSIONNUM_MAJOR(sdl), SDL_VERSIONNUM_MINOR(sdl),
                        SDL_VERSIONNUM_MICRO(sdl), IMGUI_VERSION);
    if (ImGui::MenuItem("Source code (opens the browser)")) SDL_OpenURL(kSourceUrl);
    item_tooltip("%s", kSourceUrl);
    if (ImGui::MenuItem("Copy the source link")) SDL_SetClipboardText(kSourceUrl);
    ImGui::EndMenu();
}

// A row of buttons that goes on to a new line where the window ends: before
// an item `w` wide, in place of SameLine().
static void same_line_if_room(float w) {
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w <= right) ImGui::SameLine();
}
static float text_width(const char *text) { return ImGui::CalcTextSize(text, nullptr, true).x; }
static float button_width(const char *label) { return text_width(label) + ImGui::GetStyle().FramePadding.x * 2; }
static float checkbox_width(const char *label) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + text_width(label);
}

// The height of what a window has under a list, taken as its function ends:
// the list fills the window down to that in the next frame (in place of a
// share of the window that leaves it empty at the bottom).
struct Below {
    float &keep;
    float from = ImGui::GetCursorPosY();
    ~Below() { keep = ImGui::GetCursorPosY() - from; }
};

// A hint after a line's buttons: on the line where it has the room, under
// it and wrapped where it hasn't.
static void hint_after(const char *text) {
    same_line_if_room(text_width(text));
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

class App {
public:
    App(const Options &o, Session &session, Shell &shell)
        : o_(o), session_(session), shell_(shell), doc_(session), timeline_(doc_.game()) {
        timeline_.run_edits_later(true);
    }
    ~App();
    bool init(std::string &error);
    // Runs until the window closes, or for `frames` frames if not 0 (then
    // writing the window to `screenshot`, if given), or another set is to
    // be opened (File > Open ROM): then gives its path.
    std::optional<fs::path> run(int frames, const fs::path &screenshot);
    // A message at the end of the menu bar, for a few seconds.
    void say(const std::string &text) { message(text); }
    // The patch to open this set with next (File > Open patch): run() ends
    // with the set's own path then.
    std::optional<fs::path> take_next_patch() { return std::exchange(next_patch_, std::nullopt); }
    bool take_next_alone() { return std::exchange(next_alone_, false); }
    // Drives the UI as a user would (a stroke on the open block, then
    // Ctrl+Z) and reports what happened: for tests.
    void self_test() { self_test_ = true; }
    // The Scenes window's tab to show first: 0 Scenes, 1 Enemies, 2 Objects.
    void open_scenes_tab(int tab) { scenes_tab_ = tab; }
    // Picks a spawn step (SpawnStep::at) for the Enemy window.
    void pick_step(u32 at) { pick_spawn(at); }
    // Drives the UI from a script of mouse, key and text input (one line a
    // command, see script_step()), for tests and for trying it out without
    // a person at it. The editor quits at its end.
    bool load_script(const fs::path &path, std::string &error);
    // Opens tiles from the start: "BANK:CODE[:WxH]" (bank by number, code in hex).
    bool open_at_start(const std::string &what);
    // Loads a timeline (.tadtimeline), runs through it and stops at frame
    // `at` (at least 1: a frame drawn).
    bool load_timeline(const fs::path &path, int at = 1);

private:
    // Frame.
    void run_game(bool sound = true);
    void push_audio();
    void speed_button();
    void draw_ui();
    void shortcuts();
    void menu_bar();
    void dock_space();
    void game_window();
    void tiles_window();
    void editor_window();
    void palette_window();
    void tilemap_window();
    void sprites_window();
    void timeline_window();
    void scenes_window();
    void scene_list(const std::vector<SceneInfo> &scenes, const GameState &g, int shown);
    void go_to_scene(int scene);
    // A row picked in a list (Flow, Scenes, the Enemies tab) takes Game to its
    // frame, unless Game's lock is on: false then (and when f < 0).
    bool list_go(int f);
    int scene_shown_at(const Section &x) const;
    void new_game_at(int scene);
    void scene_ask_popup();
    void play_ending(int which);
    void edit_scene(int scene);
    bool timeline_has_only_a_new_game() const;
    bool reach_scene();
    void enemies_tab(const std::vector<SceneInfo> &scenes, const GameState &g, int scene);
    void objects_tab(const std::vector<SceneInfo> &scenes, int scene);
    void change_script(int scene, const ScriptEdit &edit);
    // A new scene after scenes()[scene] (Inspect::add_scene()): one undo step.
    void add_scene(int scene, bool empty);
    // The scenes in this order (Inspect::arrange_scenes()), a card before a
    // scene or not, a scene's map or colours: one undo step each.
    void arrange_scenes(const std::vector<int> &order, int pick);
    void scene_writes(const ScriptWrites &out, int from_frame, const std::function<void()> &before_rerun = {});
    // Where the program ROM's free space begins: the 0xff bytes the dump
    // ends with.
    u32 free_from() const {
        if (!free_from_) {
            std::span<const u8> dump = doc_.dumped_region("maincpu");
            if (dump.empty()) dump = doc_.region("maincpu");
            u32 at = static_cast<u32>(dump.size());
            while (at > 0 && dump[at - 1] == 0xff) --at;
            free_from_ = at;
        }
        return *free_from_;
    }
    mutable std::optional<u32> free_from_;
    void scene_layout(const std::vector<SceneInfo> &scenes, int scene, ImVec2 origin, float sx, float sy, bool enemy_over, bool covered,
                      bool *took_click);
    void enemy_window();
    void database_window();
    void sounds_window();
    void memory_window();
    // The Flow window: the game's sequence (the attract mode's screens, a
    // game's scenes step by step, its end) and the demos (and recording one).
    void attract_window();
    void demos_tab();
    void screens_tab();
    // A row of the sequence for a step of the game's flow (GameFlow), and
    // the picked one's numbers.
    struct FlowPick {
        int part = -1;  // 0 the start, 1 a scene, 2 the players out, 3 the end of the game
        int scene = -1, step = -1;
        bool operator==(const FlowPick &) const = default;
    };
    void flow_row(const FlowStep &st, FlowPick key, size_t index);
    void flow_details(const FlowStep &st, FlowPick key);
    int flow_frames(const FlowStep &st);  // with its fades; -1: as it's played
    // The frame on the timeline where a step of Flow shows (-1: not played
    // there): an attract screen's, or a step of a game's.
    int attract_frame(size_t step);
    int flow_frame(FlowPick key);
    int walk_steps(const std::vector<FlowStep> &steps, size_t k, const Section &x, int shown, int clear);
    const std::vector<SoundInfo> &sound_list();
    // The Texts window: the strings the program prints (Inspect::texts()),
    // typed over in place.
    void texts_window();
    const std::vector<TextString> &text_list();
    void write_text(const TextString &t, const std::string &typed);
    // The Frames window: the sprite frames (Inspect::sprite_frames()), their
    // pieces moved and changed, and the animation lists (Inspect::animations()).
    void frames_window();
    void frame_tab();
    void animation_tab();
    const std::vector<SpriteFrame> &frame_list();
    const std::vector<AnimationList> &animation_list();
    const SpriteFrame *frame_of(u32 number);
    void write_frame(u32 number, const std::vector<FramePiece> &pieces, const char *done);
    void write_animation(int index, const std::vector<u32> &frames, int loop);
    // The frame's sprites drawn at `zoom` with (0, 0) at `origin`; true: drawn.
    bool draw_frame(ImDrawList *dl, ImVec2 origin, float zoom, u32 frame, int colour, Texture &tex,
                    int moved = -1, int dx = 0, int dy = 0);
    // The HUD window: the parts of the HUD (Inspect::hud()), moved by row
    // and column or dragged as boxes, here or on Game.
    void hud_window();
    const Hud &hud_parts();
    void move_hud_part(int part, int row, int column);
    // The parts' boxes over the last item (a picture of the screen from
    // `origin`, `sx` and `sy` a pixel): one is dragged to a cell of its own.
    // True: the mouse is the HUD's (over a part, or dragging one).
    bool hud_boxes(ImVec2 origin, float sx, float sy);
    // The texts on screen now that the editor can move (a box each, on
    // Game), and moving one: its place says where it goes. True: the mouse
    // is theirs.
    bool text_boxes(ImVec2 origin, float sx, float sy);
    void move_text_to(u32 address, int row, int column);
    // The text as the program prints it, from (row, column), in the text
    // bank's first font: into text_px_ (text_w_ x text_h_).
    void draw_text(const std::vector<u8> &bytes, int column);
    // The High scores window: the table the game begins with.
    void high_scores_window();
    void players_window();
    // The Debug window: the game's dead debug tools, patched in or out.
    void debug_window();
    // Holds the timeline's lanes `names` from this frame on, `frames` long,
    // and plays on.
    void hold_lanes(const std::vector<std::string> &names, int frames);
    void write_demos(const std::vector<DemoEdit> &demos, const std::string &done);
    void write_attract(const Attract &flow, const std::string &done);
    // The Fades window: the game's fade routines, each as it fades now.
    void fades_window();
    const Fades &fades();  // read again as the document changes
    bool fade_controls(Fade &f, bool in);
    // A call's fade, a button that edits it (its own, or as its routine has it).
    void fade_cell(u32 call);
    void write_fades(const Fades &fades, const std::string &done);
    void start_recording();
    void stop_recording(bool add);
    // A byte of work RAM as the game has it now, to type a new value in:
    // the timeline writes it as this frame is reached (Timeline::poke()).
    void ram_input(u32 address, const std::vector<RamName> &names, const char *about = nullptr);
    void play_sound(int code);
    void play_sample(int number);
    void stop_sound();
    void feed_sound();
    void database_table(CatalogEntry::Kind kind, const std::vector<const CatalogEntry *> &entries,
                        const std::function<bool(int)> &in_level);
    void database_objects(const std::vector<const CatalogObject *> &objects);
    void database_cans(const std::function<bool(int)> &in_level);
    void database_extras();
    void can_look(u32 frame, int attr, int scene, float box);
    void database_look(const CatalogEntry &e);
    bool scene_frames(int scene, int *from, int *to) const;
    // Traces a scene's frames on a thread of its own, on a copy of the game
    // (Timeline::copy()), while the editor goes on; traced_ gets the lives
    // when it's done (take_trace()).
    void trace_scene(int scene);
    void take_trace();
    void stop_traces();
    const SlotLife *traced_life(const SpawnStep &st) const;
    std::optional<TracedField> traced_row(const SlotLife &l, int offset);
    u32 spawn_of_life(const SlotLife &l) const;
    bool scripted(const SlotLife &l, int scene);
    std::vector<int> left_by(int life, int scene);
    void traced_fields(const char *id, const SlotLife &shown, int scene, float height);
    void left_tab(const SlotLife &life, const std::vector<int> &left, int scene);
    void object_left(const SceneObject &o, int scene);
    std::vector<SpriteInfo> screen_sprites_of(const LivePicture &e) const;
    void open_spawn_sprites(int scene, const SpawnStep &st);
    std::vector<SpriteInfo> type_look(int type) const;
    void enemy_tooltip(int type, const char *text);
    u32 open_after_trace_ = 0;  // a step whose enemy opens once the trace is in
    u32 look_step_ = 0;         // the step whose enemy open_spawn_sprites() opened: look_ its sprites
    std::vector<SpriteInfo> look_;
    void frame_preview(u32 frame, u32 attr, float zoom);
    // Drawn with `tex` (one a picture, for several in a frame), or preview_tex_.
    // `box` (x0, y0, x1, y1): the picture's, fixed (for the steps of an
    // animation); else the sprites'.
    // `recolour`: each pen's colour as it shows (its colour, the pen, and
    // the ARGB the palette has for it).
    using Recolour = std::function<u32(u32 colour, int pen, u32 argb)>;
    void sprites_preview(const std::vector<SpriteInfo> &parts, float zoom, Texture *tex = nullptr,
                         const std::array<int, 4> *box = nullptr, const Recolour *recolour = nullptr);
    // A traced life's animation, round and round: each frame and attribute
    // it took (SlotLife::changes), for as long as it had it.
    struct LifeLook {
        u64 revision = ~0ull;
        int scene = -1, first = -1, slot = -1, to = -1;
        std::vector<std::pair<std::vector<SpriteInfo>, int>> steps;  // the sprites, the frames shown
        int total = 0;
        std::array<int, 4> box{};
        Texture tex;
    };
    LifeLook life_look_;
    // Draws `life`'s look as it moved (false: no frames kept, nothing drawn).
    bool life_animation(const SlotLife &life, int scene, float zoom);
    // PNG out and in of sprites put together: `sprites` are kept for the
    // path asked for; `name` suggests the file.
    // `palette`: the colours to write and read the picture in (none: as
    // the game has them now).
    void sprites_png_buttons(const std::vector<SpriteInfo> &sprites, const std::string &name,
                             const std::vector<u32> *palette = nullptr);
    // Clicking a sprite: open it, or (`add`, Ctrl held) add it to the group
    // or take it out.
    void pick_sprite(const SpriteInfo &s, bool add);
    bool in_group(int index) const;
    // The pen colours the editor shows (Grey too), for pictures.
    PenColour pens() const;
    // The pens in `palette`'s colours (XRGB, as Inspect::palette() has them),
    // or grey ones.
    PenColour palette_pens(const std::vector<u32> &palette) const;
    bool read_picture(const fs::path &path, Picture &picture);
    void write_picture(const fs::path &path, const Picture &picture);
    void report_put(const fs::path &path, const PutResult &r);
    void path_popup();
    void mod_popup();
    void quit_popup();
    // The suggested zip for Save as ROM, from the mod's name and version as typed.
    fs::path zip_suggestion() const;
    // Whether `path` is where the game's ROMs were loaded from.
    bool is_source_rom(const fs::path &path) const;
    bool ask_quit_ = false, quit_now_ = false;
    std::optional<fs::path> pending_open_;  // a set to open, once the edits are saved or let go
    std::optional<fs::path> next_patch_;    // the patch to open it with (File > Open patch)
    bool next_alone_ = false;               // ... or with none, its own neither (File > Open without its patch)
    // Undo and redo, with what a step took along that isn't in the ROMs.
    void undo_step(bool redo);
    // A step that moved the scenes: the place each had before (by its place
    // after), and after (by its place before), for "New games begin at".
    struct SceneMove {
        std::vector<int> back, forth;
    };
    std::map<u64, SceneMove> scene_moves_;
    // A step that moved steps of a script in the ROM (from, to): what is
    // kept by a step's address follows them, and back with an undo.
    std::map<u64, std::vector<std::pair<u32, u32>>> step_moves_;
    void steps_moved(const std::vector<std::pair<u32, u32>> &moved, bool back);
    fs::path patch_known_;                  // the patch opened or last saved: Save patch writes over no other unasked
    std::optional<fs::path> overwrite_ask_; // a patch file Save patch would write over, asked first
    void overwrite_popup();
    // The step library: what can go into a scene's enemy script, dragged
    // into the Enemies tab.
    bool show_library_ = false, focus_library_ = false;
    int library_wait_ = 60;            // the frames a new wait waits
    std::vector<u32> drag_steps_;      // the steps dragged in the Enemies tab
    std::optional<ScriptItem> library_insert_;  // double-clicked: after the step picked
    int enemies_scene_ = -1;           // the scene the Enemies tab shows
    void library_window();
    std::optional<fs::path> open_next_;     // a set to open: run() ends with it
    void status_bar();

    // Helpers.
    u32 pen_colour(const GfxBank &bank, u32 colour, int pen) const;
    void tile_pixels(int bank, u32 code, u32 colour, u32 *dst, int pitch, bool backdrop, const Recolour *recolour = nullptr);
    void open_block(const Block &block);
    void select_tile(int bank, u32 code, u32 colour);
    void message(std::string text);
    void ask_path(PathAction action, const std::string &title, fs::path suggestion);
    void do_path(PathAction action, const fs::path &path);
    fs::path work_dir() const;
    fs::path default_patch_path() const;
    std::string block_name() const;
    void save_screenshot(const fs::path &path);
    void self_test_step(int frame);
    void set_hidden_layers(u32 mask);
    // The DIP switches the game runs with: the timeline keeps them (and
    // saves them), and runs again with them. A setting's menu or combo.
    void set_dips(u32 value);
    void dip_menu(const DipSetting &d);
    bool dip_combo(const DipSetting &d, float width);
    int first_frame_of(int first_scene, int last_scene) const;
    // Changes a number in the program ROM (an edit of scene `scene`): the
    // timeline runs again from where that scene first comes.
    // `from`: the first frame that reads it (-1: the scene's first).
    void set_rom(const RomValue &v, int value, int scene, int from = -1);
    int spawn_read_at(int scene, const SpawnStep &st, bool moves) const;
    // The frame the game runs to (after an edit, again from the one it
    // changed): a slice of the run each editor frame, so that the editor
    // goes on drawing while a long one goes on (Timeline::seek_toward()).
    // The picture stays as it was until the game gets there. -1: there.
    // Then catch_then_, if not -1.
    void go_to(int f);
    void catch_up();
    // The program changed from frame f on (Timeline::changed_from()). While
    // a drag or typing goes on and a run is under way, the run ends first
    // (with the bytes as they are then), so that the picture shows the edit
    // as it goes; the frames from f run again after it (held_from_).
    void rom_changed(int f);
    int held_from_ = -1;
    bool editing_now() const {
        return ImGui::GetCurrentContext() && (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsAnyItemActive());
    }
    bool catching_up() const { return catch_up_ >= 0; }
    int catch_up_ = -1, catch_then_ = -1;
    int catch_start_ = -1;  // the frame the run began at, for its progress
    // A number of the program ROM in a table: drag it, or click it and type;
    // one undo step for each. Changed from the dump, it's tinted, and a
    // right-click puts the dump's back. True: *out is the new value.
    bool rom_input(const char *id, const RomValue &v, int shown_dy, int *out, bool hex = false, float width = -FLT_MIN);
    bool field_input(const char *id, const RomValue &v, SlotField::Shown shown, int *out, float width = -FLT_MIN);
    bool dumped_value(const RomValue &v, int *was) const;
    void edit_gesture();  // after an input: its edits undo as one step
    bool end_edit_soon_ = false;
    bool script_step();  // false: quit
    void push_mouse(float x, float y);
    void push_button(float x, float y, bool down, bool right, int clicks);
    void push_key(const std::string &name, const std::vector<std::string> &mods, bool down);
    void dump_windows(const fs::path &path) const;

    const Options &o_;
    Session &session_;
    Shell &shell_;
    Document doc_;
    // The game since reset: the game runs through it, and records what is
    // played at its end.
    Timeline timeline_;

    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    SDL_AudioStream *audio_ = nullptr;
    // The Sounds window: what the sound program has (read when it opens),
    // and what plays on a sound board of its own, on a stream of its own
    // (the game's sound waits meanwhile).
    bool show_sounds_ = false;
    bool show_texts_ = false;
    bool show_hud_ = false;
    bool show_frames_ = false;
    u64 frames_revision_ = ~0ull, animations_revision_ = ~0ull;
    std::vector<SpriteFrame> frames_;
    std::vector<AnimationList> animations_;
    u32 frame_pick_ = 0x10;  // the frame's number
    int piece_pick_ = -1;
    int frame_colour_ = 0;   // the colour frames are shown in (an object's)
    char frame_find_[16] = "";
    char frame_copy_[16] = "";
    bool to_frames_tab_ = false, to_animations_tab_ = false;
    struct PieceDrag {
        int piece = -1;
        ImVec2 from;
        int dx = 0, dy = 0;  // pixels moved
    };
    std::optional<PieceDrag> piece_drag_;
    Texture frame_tex_, anim_tex_;
    int anim_pick_ = 0;
    int anim_speed_ = 8;       // game frames a step, in the preview
    char anim_find_[16] = "";  // a frame the lists shown have
    std::map<int, std::string> anim_typing_;
    u64 hud_revision_ = ~0ull;
    Hud hud_;
    int hud_pick_ = -1;
    struct HudDrag {
        int part = -1;
        int row = 0, column = 0;  // the cell grabbed, in the part
        ImGuiID on = 0;           // the picture it is dragged on
    };
    std::optional<HudDrag> hud_drag_;
    bool hud_on_game_ = false;  // the HUD's boxes on Game
    struct TextDrag {
        u32 address = 0;
        int grab = 0;   // the character grabbed, from the text's first
        ImGuiID on = 0;
    };
    std::optional<TextDrag> text_drag_;
    bool texts_on_game_ = false;  // the texts' boxes on Game
    int text_move_[2] = {0, 0};   // the Texts window's row and column for the text picked
    u32 text_move_of_ = 0;        // ... whose they are
    u64 texts_revision_ = ~0ull;
    std::vector<TextString> texts_;
    u32 text_pick_ = 0;                        // the address picked
    std::map<u32, std::string> text_typing_;   // what's typed over a text, not yet written
    char text_find_[64] = "";
    Texture text_tex_;
    std::vector<u32> text_px_;
    int text_w_ = 0, text_h_ = 0;
    bool show_memory_ = false;
    bool show_attract_ = false;
    u64 attract_revision_ = ~0ull;  // the document's revision the demos and screens were read at
    std::vector<DemoInfo> demos_;
    Attract attract_;
    int demo_pick_ = -1, screen_pick_ = -1;
    bool game_lock_ = false;  // Game's lock: picks in the lists leave the frame on Game as it is
    GameFlow flow_;
    FlowPick flow_pick_;
    bool show_high_scores_ = false;
    u64 high_scores_revision_ = ~0ull;
    HighScores high_scores_;
    bool show_players_ = false;
    u64 players_revision_ = ~0ull;
    std::vector<u32> players_palette_;  // the first scene's colours, as its setup loads them
    PlayerLooks players_;
    std::vector<PlayerLook> players_want_;  // as a colour slider has them while it's dragged
    Texture player_tex_[6];
    Texture cross_tex_[6];  // each player's crosshair
    bool show_debug_ = false;
    u64 debug_revision_ = ~0ull;
    std::vector<DebugTool> debug_tools_;
    bool show_fades_ = false;
    u64 fades_revision_ = ~0ull;
    Fades fades_;
    bool fade_preview_ = true;
    int record_scene_ = 0, record_difficulty_ = 3;  // what the next demo recorded plays
    // A demo being recorded: the game runs to it from reset, and the
    // timeline it took the place of is put back after.
    struct Recording {
        int scene = 0, difficulty = 3;
        Timeline::Kept kept;
        bool paused = false;
    };
    std::optional<Recording> recording_;
    u32 memory_go_ = 0;    // the Memory window shows this address, once
    u32 memory_pick_ = 0;  // ... the byte picked there, to type in
    u64 sounds_revision_ = ~0ull;  // the document's revision they were read at
    std::vector<SoundInfo> sounds_;
    std::vector<SampleInfo> samples_;
    std::unique_ptr<SoundTest> sound_test_;
    SDL_AudioStream *test_audio_ = nullptr;
    int playing_code_ = -1, playing_sample_ = -1;
    bool sounds_unused_only_ = false;
    float music_seconds_ = 90.0f;
    int wav_code_ = -1, wav_sample_ = -1;  // what WAV out writes
    float scale_ = 1.0f;

    // Game.
    bool paused_ = false;
    bool step_ = false;
    int speed_ = 1;  // frames run for each shown (frontend::kSpeeds; F9)
    bool sound_ = true;
    bool game_focus_ = false;
    // Gamepads (as tadrecomp reads them, with the settings file's
    // [gamepadN] if one was given), and on a trackball game, the mouse:
    // held (relative mode) till Esc, it rolls player 1's trackball.
    frontend::Pads pads_;
    bool ball_held_ = false;
    float ball_dx_ = 0, ball_dy_ = 0;
    void hold_ball(bool on);
    Texture game_tex_{SDL_PIXELFORMAT_XRGB8888};
    bool sprite_boxes_ = true;
    int hot_sprite_ = -1;  // SpriteInfo::index of the open sprite
    std::vector<SpriteInfo> sprites_;
    std::vector<SpriteInfo> sprite_group_;    // picked with Ctrl+click, as they were then
    std::vector<SpriteInfo> picture_sprites_;  // for the PNG out or in asked for
    std::vector<u32> picture_palette_;         // its colours (empty: as they are now)
    std::vector<LookFrame> picture_play_;      // for the GIF out asked for
    std::vector<u32> palette_;
    // Where set: the colours pictures are drawn in, in place of the palette
    // as the game has it now (which fades).
    const std::vector<u32> *pen_palette_ = nullptr;
    std::vector<std::string> layers_;  // the board's, back to front
    u32 hidden_layers_ = 0;            // bit n: layers_[n] not drawn

    // Windows.
    bool show_game_ = true, show_tiles_ = true, show_editor_ = true, show_palette_ = true, show_tilemap_ = true,
         show_sprites_ = true, show_timeline_ = true, show_scenes_ = true, show_enemy_ = true, show_database_ = true;
    bool reset_layout_ = false;

    // Timeline window.
    float tl_zoom_ = 3.0f;    // pixels a frame (before the display's scale)
    bool tl_p2_ = false;      // the other players' lanes (2 on, to the game's count), also when empty
    int tl_players_ = 2;      // the game's players, as of tl_players_rev_ (Inspect::players())
    u64 tl_players_rev_ = ~0ull;
    bool tl_enemies_open_ = true;  // a row for each enemy under the enemies row
    // The enemies' rows hidden: by the step that sent them in (0xff000000 |
    // type for those of no step known).
    std::set<u32> tl_hidden_;
    u32 tl_menu_key_ = 0;  // the row the right-click menu is about
    u32 tl_only_ = 0;      // the row kept by "Hide all the others": on Game, its enemies' sprites alone
    // On Game, the sprites of the enemies whose rows are hidden go too (or
    // all but those of the row kept): what the board was told last.
    std::vector<u32> sprite_slots_;
    bool sprite_only_ = false;
    void sync_enemy_sprites();
    int tl_new_length_ = 8;   // frames a new press holds
    int tl_drag_ = 0;         // a press dragged: 1 moved, 2 made longer or shorter
    Press tl_press_;
    float tl_drag_x_ = 0;
    bool tl_scrub_ = false;   // going along the ruler with the mouse held
    bool tl_show_now_ = true; // scroll the line of now into view (once)
    Texture thumb_tex_;
    std::vector<u32> thumb_px_;
    fs::path timeline_path_;
    ImVec2 tl_lane0_{};       // the left of frame 0 in the first lane, on screen (tests)
    float tl_px_ = 1, tl_lane_h_ = 1;

    // Tile browser.
    int bank_ = 0;
    u32 colour_ = 0;
    bool grey_ = false;
    int columns_ = 16;
    int sheet_zoom_ = 2;
    int block_w_ = 1, block_h_ = 1;
    bool block_columns_ = false;
    // What a sheet PNG holds: tiles from sheet_first_, sheet_count_ of them
    // (0: to the bank's end), in cells of block_w_ x block_h_; the font
    // picked for it (Inspect::fonts()), or -1.
    u32 sheet_first_ = 0, sheet_count_ = 0;
    int sheet_font_ = -1;
    u32 sheet_from() const;
    u32 sheet_tiles() const;
    // The font picked, while the tiles are as it has them (its bank, W, H).
    std::optional<TextFont> picked_font() const;
    SheetCells sheet_cells() const;
    u32 goto_code_ = 0;
    std::optional<u32> scroll_to_;
    Texture sheet_tex_;
    std::vector<u32> sheet_px_;

    // Pixel editor.
    Block block_;
    int tool_ = 0;  // 0 pencil, 1 fill, 2 pick
    int fg_ = 1, bg_ = 0;
    int zoom_ = 12;
    bool fit_zoom_ = false;  // on the next draw, zoom the canvas to fit the block (at most 12)
    bool grid_ = true;
    int last_x_ = -1, last_y_ = -1;
    std::vector<u8> clip_;
    int clip_w_ = 0, clip_h_ = 0;
    Texture block_tex_;
    std::vector<u32> block_px_;
    ImVec2 canvas_origin_{};
    bool self_test_ = false;
    std::vector<u8> self_test_pens_;

    // Tilemaps.
    int layer_ = 0;
    int map_zoom_ = 1;
    bool map_grid_ = false;
    int map_mode_ = 0;  // 0 pick, 1 paint
    bool map_rom_ = true;       // paint into the scene's map in the program ROM too
    bool map_stroke_ = false;   // painting cells: one undo step
    // Where the cells came from (trace_tiles()): the last seconds before the
    // frame on screen run again on a thread, on a copy of the game.
    struct TileJob {
        int from = 0, to = 0;
        std::atomic<bool> stop{false}, done{false};
        std::atomic<int> ran{0};
        TileSources sources;
        std::thread thread;
    };
    std::unique_ptr<TileJob> tile_job_;
    TileSources tile_sources_;
    int source_seconds_ = 20;
    bool map_sources_ = true;       // tint the cells by where they came from
    bool map_source_rom_ = true;    // paint into the ROM a cell came from
    void trace_tile_sources();
    void take_tile_sources();

    // Scenes window and the scene's layout on the game (Blood Bros.).
    int scene_pick_ = -1;     // the scene its tabs show; -1: the one on screen
    int scene_goal_ = -1;     // a new game runs on to this scene (reach_scene())
    int ending_goal_ = -1;    // ... and then into this ending (GameFlow::endings), play_ending()
    int ending_ask_ = -1;     // the ending to play once a new game is all right
    std::vector<std::pair<int, u32>> ending_pokes_;  // the frames and addresses it wrote, taken away by a new game
    int scene_ask_ = -1;      // a new game at this scene, once asked (the timeline has presses)
    int scenes_tab_ = -1;     // a tab to open (open_scenes_tab()), once
    u32 hot_step_ = 0;        // SpawnStep::at picked (in the window or on the game)
    std::vector<u32> step_sel_;  // the steps picked in the Enemies tab (Ctrl+, Shift+click), hot_step_ among them
    u32 step_anchor_ = 0;        // where a Shift+click's run begins
    // Bring a window to the front (its tab, docked) the next time it's drawn.
    bool focus_editor_ = false, focus_enemy_ = false, focus_scenes_ = true;
    // Up and Down (Home, End) in a list whose window has the keyboard, with
    // nothing typed: the row to pick, from row `at` (-1: none) of `n`; -1:
    // none pressed. While a list has the keyboard, the keys don't move
    // between the window's buttons too (list_keys_).
    bool list_keys_ = false;
    int list_key(int at, int n) {
        if (n <= 0 || ImGui::GetIO().WantTextInput || !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
            return -1;
        list_keys_ = true;
        int to = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) to = at < 0 ? n - 1 : at - 1;
        else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) to = at < 0 ? 0 : at + 1;
        else if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) to = 0;
        else if (ImGui::IsKeyPressed(ImGuiKey_End, false)) to = n - 1;
        return to < 0 ? -1 : std::clamp(to, 0, n - 1);
    }
    int scroll_to_scene_ = -1;     // the Scenes tab shows this row
    bool scroll_to_sprite_ = false;  // the Sprites list shows hot_sprite_
    bool scroll_to_step_ = false;  // the Enemies tab shows hot_step_
    bool scroll_to_object_ = false; // the Objects tab shows hot_object_
    // An object picked on the game: the Objects tab opens at it.
    void pick_object(u32 record) {
        hot_object_ = record;
        object_sel_.assign(1, record);
        object_anchor_ = record;
        scene_pick_ = -1;
        scenes_tab_ = 2;
        scroll_to_object_ = true;
        focus_scenes_ = true;
    }
    u32 scroll_at_ = 0, flash_at_ = 0;  // a step the Enemies tab shows (and lights up for a moment)
    float steps_fixed_w_ = 0;           // the Enemies table's columns but Step, as the last frame laid them out
    float screens_below_ = 0, objects_below_ = 0;  // what Flow and the Objects tab have under their lists (Below)
    bool samples_open_ = false;                    // the Sounds window's samples are shown
    u64 flash_until_ = 0;
    void pick_spawn(u32 at, bool from_list = false) {
        hot_step_ = at;
        step_sel_.clear();
        if (at) step_sel_.push_back(at);
        step_anchor_ = at;
        if (!at) return;
        focus_enemy_ = true;
        if (!from_list) {
            scroll_to_step_ = true;
            scenes_tab_ = 1;
            focus_scenes_ = true;
        }
    }
    u32 hot_object_ = 0;      // SceneObject::record picked
    std::vector<u32> object_sel_;  // the objects picked in the Objects tab (Ctrl+, Shift+click), hot_object_ among them
    u32 object_anchor_ = 0;        // where a Shift+click's run begins
    // Hides and shows objects (Inspect::hide_objects()): one undo step.
    void hide_objects(int scene, const std::vector<u32> &hide, const std::vector<u32> &show);
    // The Game window's right-click menu: everything under the mouse, as it
    // was when clicked.
    struct GamePick {
        std::string label;
        std::function<void()> pick;
        bool separator_before = false;
    };
    std::vector<GamePick> game_picks_;
    void collect_game_picks(ImVec2 origin, float sx, float sy, ImVec2 mouse);
    void pick_live(const LiveObject &o);
    u32 spawn_of(const LiveObject &o);
    u32 record_of(const LiveObject &o) const;
    bool hit_boxes_ = false;  // what can hit or be hit, as the game has it now
    bool layout_ = true;      // the scene's objects and where its enemies come in, from the ROM
    bool moves_ = false;      // the enemy picked: where it went, a mark at each step of its moves
    int moves_apart_ = 40;    // and a picture of it every so many pixels of its way
    void enemy_moves(int scene, const SceneInfo &sc, ImVec2 origin, float sx, float sy);
    // Enemy moves' pictures of the enemy picked, left along its way: one
    // every so many pixels it went, each playing round and round the
    // frames it showed there (as the trace saw them).
    struct MovesLook {
        u64 revision = ~0ull;
        int scene = -1, first = -1, slot = -1, to = -1, apart = -1;
        struct Pic {
            SpritesPicture sp;
            std::unique_ptr<Texture> tex;
        };
        std::vector<Pic> pics;
        struct Ghost {
            int x = 0, y = 0, from = 0;  // where (with the screen's dy), the frame of its life it was there
            std::vector<std::pair<int, int>> steps;  // a picture (pics), the frames it shows
            int total = 0;
        };
        std::vector<Ghost> ghosts;
    };
    MovesLook moves_look_;
    struct Drag {
        RomValue x, y;  // as they were when the drag began
        int scene = -1;
        ImVec2 from;
        int read_at = -1;  // the first frame that reads them (set_rom())
        // A tile object (Inspect::move_tile_object()): its index in the
        // scene's objects, the program ROM as it was, the cells moved now.
        int tile_object = -1;
        std::vector<u8> program;
        int cells_x = 0, cells_y = 0;
    };
    std::optional<Drag> drag_;
    void start_drag(int scene, u32 step, u32 record, ImVec2 from);
    void drag_on(float sx, float sy);
    // A press on the game over an enemy or object as the game has it now:
    // moved a little, it drags where that came from.
    std::optional<LiveObject> live_press_;
    // Next step, Run to here (Enemies tab): the game plays on until the
    // scene's enemy script moves on from step `from` (`to` 0) or gets to
    // `to`, then pauses.
    struct StepRun {
        int scene = -1;
        u32 from = 0, to = 0;
        int frames = 0;
    };
    std::optional<StepRun> step_run_;
    // The Enemy window: a traced run of the picked scene (scene_trace.h).
    struct Traced {
        int scene = -1;
        int from = 0, to = 0;  // the frames traced
        bool stale = false;    // the program ROM changed since
        bool tracing = false;  // still on its way
        std::vector<SlotLife> lives;
    };
    Traced traced_;
    struct TraceJob {
        int from = 0, to = 0;
        std::atomic<bool> stop{false}, done{false};
        std::vector<SlotLife> lives;
        std::thread thread;
    };
    std::unique_ptr<TraceJob> trace_job_;
    std::vector<std::unique_ptr<TraceJob>> old_traces_;  // stopped, ending
    bool rom_fields_only_ = true;
    int fired_pick_ = -1;  // in traced_.lives: the thing picked of what an enemy or object fired and left
    Texture fired_tex_;
    Texture preview_tex_;
    Texture type_tex_;  // an enemy type's picture in a tooltip
    std::vector<u32> preview_px_;

    // Database window.
    std::unique_ptr<CatalogScan> scan_;
    Catalog catalog_;
    int db_group_ = 0;  // 0: by level, 1: all as one
    bool db_effects_ = false;
    bool db_play_ = true;  // the objects' looks play
    bool focus_database_ = false;  // asked for from the menu
    // An entry's animation, a picture a step, all the same size, from the
    // tiles as they were at `revision`.
    struct DbLook {
        u64 revision = ~0ull;
        bool grey = false;
        int w = 0, h = 0;
        std::vector<std::vector<u32>> steps;
        int shown = -1;
        Texture tex;
    };
    std::map<std::pair<int, int>, DbLook> db_looks_;  // by (table, type)
    struct DbObjectLook {
        int state = 0, drawn = -1;  // of CatalogObject::states: shown, and in tex (kPlaying + a picture of play)
        u64 revision = ~0ull;
        bool grey = false;
        int w = 0, h = 0;
        Texture tex;
        PlayBox box;  // of CatalogObject::play
        u64 box_revision = ~0ull;
        long frames = 0;
    };
    std::vector<CatalogObject> db_objects_;  // every scene's, read from the program as edited
    u64 db_objects_revision_ = ~0ull;
    std::map<size_t, DbObjectLook> db_object_looks_;  // by db_objects_ index
    // The scenes' bonus cans, read again after each edit, and their looks
    // (the can's first picture, in its scene's colours).
    BonusCans db_cans_;
    u64 db_cans_revision_ = ~0ull;
    std::vector<CatalogExtra> db_extras_;  // what a scan doesn't meet, before one
    u64 db_extras_revision_ = ~0ull;
    struct DbCanLook {
        u64 revision = ~0ull;
        bool grey = false;
        int w = 0, h = 0;
        Texture tex;
    };
    std::map<std::tuple<u32, int, int>, DbCanLook> db_can_looks_;  // by (frame, attr, scene)
    Texture map_tex_;
    std::vector<u32> map_px_;

    // Paths asked for, and file dialogs answering from other threads.
    PathAction path_action_ = PathAction::None;
    std::string path_title_;
    char path_buf_[1024] = {};
    bool open_path_popup_ = false;
    // The mod's name and version as typed (Save as ROM, File > Mod), and
    // the zip name last suggested from them.
    char mod_name_buf_[96] = {}, mod_version_buf_[32] = {};
    std::string zip_suggested_;
    bool open_mod_popup_ = false;
    std::mutex dialog_mutex_;
    std::optional<std::string> dialog_result_;
    bool dialog_failed_ = false;  // the system opened no file chooser (its thread says)
    bool no_chooser_ = false;     // shown in the path's popup
    fs::path patch_path_;

    std::string status_;
    u64 status_until_ = 0;

    // A UI script (--ui-script).
    struct ScriptLine {
        int line = 0;
        std::vector<std::string> words;
    };
    std::vector<ScriptLine> script_;
    size_t script_at_ = 0;
    int script_phase_ = 0;  // frames into the line
    int script_wait_ = 0;   // frames to wait before the next line
    std::string script_text_;          // a text event's characters (kept while SDL reads them)
    std::vector<SDL_Scancode> script_held_;  // keys the script holds down, for the game too
    fs::path script_shot_, script_dump_;     // to write once the frame is drawn
};

App::~App() {
    stop_traces();
    if (audio_) SDL_DestroyAudioStream(audio_);
    if (test_audio_) SDL_DestroyAudioStream(test_audio_);
}

Shell::~Shell() {
    if (ImGui::GetCurrentContext()) {
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
    }
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
}

bool Shell::init(const Options &o, std::string &error) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        error = std::string("SDL: ") + SDL_GetError();
        return false;
    }
    scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (scale <= 0) scale = 1.0f;
    // No larger than the screen has room for (a laptop's 1366x768): its usable
    // part, less a title bar. A driver without a screen (offscreen, dummy:
    // scripts and tests) has the window at its size.
    int width = static_cast<int>(1600 * scale), height = static_cast<int>(900 * scale);
    const char *const driver = SDL_GetCurrentVideoDriver();
    SDL_Rect room{};
    if (driver && std::strcmp(driver, "offscreen") != 0 && std::strcmp(driver, "dummy") != 0 &&
        SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &room) && room.w > 0 && room.h > 0) {
        width = std::min(width, room.w);
        height = std::min(height, std::max(room.h - static_cast<int>(40 * scale), room.h / 2));
    }
    window = SDL_CreateWindow("TAD reComp editor", width, height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        error = std::string("SDL window: ") + SDL_GetError();
        return false;
    }
    renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        error = std::string("SDL renderer: ") + SDL_GetError();
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.ConfigDragClickToInputText = true;  // a click on a number types it, a drag changes it
    if (!o.saves.empty()) {
        std::error_code ec;
        fs::create_directories(o.saves, ec);
        ini_path_ = (o.saves / "tadedit-layout.ini").string();
        io.IniFilename = ini_path_.c_str();
    } else {
        io.IniFilename = nullptr;
    }
    // The default font, and the letters it lacks (Turkish ones...) from
    // another merged into it.
    io.Fonts->AddFontDefault();
    ImFontConfig extra;
    extra.MergeMode = true;
    extra.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(kExtraFont), static_cast<int>(kExtraFontSize), 0.0f, &extra);
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.FrameRounding = 2.0f;
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);
    std::snprintf(path_buf_, sizeof path_buf_, "%s", o.roms.string().c_str());
    return true;
}

void Shell::open_dialog(bool folder, const std::string &where) {
    auto callback = [](void *self, const char *const *files, int) {
        Shell *shell = static_cast<Shell *>(self);
        std::lock_guard lock(shell->dialog_mutex);
        if (!files) shell->dialog_failed = true;  // no chooser on this system
        else if (files[0]) shell->dialog_result = files[0];  // none: cancelled
    };
    static const SDL_DialogFileFilter kZip[] = {{"ROM set (zip)", "zip"}};
    if (folder) SDL_ShowOpenFolderDialog(callback, this, window, where.c_str(), false);
    else SDL_ShowOpenFileDialog(callback, this, window, kZip, 1, where.c_str(), false);
}

void Shell::screenshot(const fs::path &path) {
    SDL_Surface *s = SDL_RenderReadPixels(renderer, nullptr);
    if (!s) return;
    SDL_Surface *c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_XRGB8888);
    SDL_DestroySurface(s);
    if (!c) return;
    std::vector<u32> px(static_cast<size_t>(c->w) * c->h);
    for (int y = 0; y < c->h; ++y)
        std::memcpy(&px[static_cast<size_t>(y) * c->w], static_cast<const u8 *>(c->pixels) + static_cast<size_t>(y) * c->pitch,
                    static_cast<size_t>(c->w) * 4);
    write_png(path, c->w, c->h, px.data());
    SDL_DestroySurface(c);
}

std::optional<fs::path> Shell::run_empty(const std::string &why, int frames, const fs::path &screenshot_path) {
    SDL_SetWindowTitle(window, "TAD reComp editor");
    std::optional<fs::path> picked;
    bool no_chooser = false;
    for (int frame = 0;; ++frame) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT ||
                (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(window)))
                return std::nullopt;
            // A zip or a folder dropped on the window: open it.
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) picked = fs::path(e.drop.data);
        }
        {
            std::lock_guard lock(dialog_mutex);
            if (dialog_result) {
                picked = fs::path(*dialog_result);
                dialog_result.reset();
            }
            no_chooser |= dialog_failed;
            dialog_failed = false;
        }
        if (picked) return picked;

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        if (ImGui::BeginMainMenuBar()) {
            if (ImGui::BeginMenu("File")) {
                if (ImGui::MenuItem("Open ROM...")) open_dialog(false, path_buf_);
                if (ImGui::MenuItem("Open ROM folder...")) open_dialog(true, path_buf_);
                ImGui::Separator();
                if (ImGui::MenuItem("Quit")) return std::nullopt;
                ImGui::EndMenu();
            }
            about_menu(nullptr);
            ImGui::EndMainMenuBar();
        }
        // The page: where to open a set from.
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f),
                                ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(620 * scale, 0), ImGuiCond_Always);
        ImGui::Begin("Open a ROM set", nullptr,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking);
        ImGui::TextWrapped("No ROM set is open. Open your dump of one of the games: its zip (bloodbro.zip...), or a "
                           "folder of sets. File > Open ROM..., Browse below, or drop the zip on this window.");
        if (!why.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.45f, 1.0f));
            ImGui::TextWrapped("Not opened: %s", why.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        ImGui::SetNextItemWidth(-1);
        const bool enter = ImGui::InputTextWithHint("##roms", "path to a zip, or a folder of sets", path_buf_,
                                                    sizeof path_buf_, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Browse...")) open_dialog(false, path_buf_);
        ImGui::SameLine();
        if (ImGui::Button("Folder...")) open_dialog(true, path_buf_);
        ImGui::SameLine();
        ImGui::BeginDisabled(!path_buf_[0]);
        if ((ImGui::Button("Open") || enter) && path_buf_[0]) picked = fs::path(path_buf_);
        ImGui::EndDisabled();
        if (no_chooser)
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "This system opened no file chooser: type the path above, or drop the zip here.");
        ImGui::Spacing();
        ImGui::TextDisabled("Sets it plays:");
        for (const romset::SetDef *d : all_sets()) ImGui::TextDisabled("  %-10s %s", d->name, d->title);
        ImGui::End();

        ImGui::Render();
        const ImGuiIO &io = ImGui::GetIO();
        SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(renderer, 24, 24, 28, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        if (frames && frame + 1 >= frames) {
            if (!screenshot_path.empty()) screenshot(screenshot_path);
            return std::nullopt;
        }
        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }
}

bool App::init(std::string &error) {
    (void)error;
    window_ = shell_.window;
    renderer_ = shell_.renderer;
    scale_ = shell_.scale;
    const std::string title = std::string("TAD reComp editor - ") + session_.set.def->title;
    SDL_SetWindowTitle(window_, title.c_str());

    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        const SDL_AudioSpec spec{SDL_AUDIO_S16, 1, doc_.game().audio_rate()};
        audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (audio_) SDL_ResumeAudioStreamDevice(audio_);
    }

    patch_path_ = default_patch_path();
    if (o_.patches.size() == 1) patch_known_ = o_.patches.front();
    // The first sprite bank, else the first bank.
    for (size_t i = 0; i < doc_.banks().size(); ++i)
        if (doc_.banks()[i].name.find("Sprite") != std::string::npos) bank_ = static_cast<int>(i);
    palette_ = doc_.inspect().palette();
    layers_ = doc_.inspect().layers();
    // On a game the editor knows, its hit boxes say more than the sprites'.
    if (!doc_.inspect().scenes().empty()) sprite_boxes_ = false;
    timeline_path_ = work_dir() / (std::string(session_.set.def->name) + ".tadtimeline");

    // The pads: their buttons as the settings file has them; those in
    // already (their events went by before this set was opened).
    frontend::Ini ini;
    if (!o_.settings.empty()) ini.load(o_.settings);
    pads_.load(ini, false);
    speed_ = parse_speed(o_.feature("speed", ini.get("game", "speed", "1")));
    int count = 0;
    if (SDL_JoystickID *ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) pads_.added(ids[i]);
        SDL_free(ids);
    }
    return true;
}

void App::hold_ball(bool on) {
    if (on == ball_held_) return;
    ball_held_ = on;
    ball_dx_ = ball_dy_ = 0;
    SDL_SetWindowRelativeMouseMode(window_, on);
    // Meanwhile the mouse is the game's only.
    ImGuiIO &io = ImGui::GetIO();
    if (on) io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;
    else io.ConfigFlags &= ~(ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange);
}

bool App::load_timeline(const fs::path &path, int at) {
    std::string error;
    if (!timeline_.load(path, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    timeline_path_ = path;
    paused_ = true;
    // Through it once, for the pictures at its keyframes; then frame `at`.
    go_to(timeline_.length());
    catch_then_ = std::clamp(at, std::min(1, timeline_.length()), timeline_.length());
    tl_show_now_ = true;
    return true;
}

void App::set_dips(u32 value) {
    if (value == timeline_.dips()) return;
    timeline_.set_dips(value);
}

// The choice a setting has in `dips` (nullptr: none of them).
static const DipChoice *dip_choice(const DipSetting &d, u32 dips) {
    for (const DipChoice &c : d.choices)
        if ((c.value & d.mask) == (dips & d.mask)) return &c;
    return nullptr;
}

void App::dip_menu(const DipSetting &d) {
    const u32 dips = timeline_.dips();
    const DipChoice *now = dip_choice(d, dips);
    const DipChoice *was = dip_choice(d, timeline_.default_dips());
    if (!ImGui::BeginMenu(d.name.c_str())) return;
    for (const DipChoice &c : d.choices) {
        const std::string label = c.label + (&c == was ? " (default)" : "");
        if (ImGui::MenuItem(label.c_str(), nullptr, &c == now)) set_dips((dips & ~d.mask) | (c.value & d.mask));
    }
    ImGui::EndMenu();
}

bool App::dip_combo(const DipSetting &d, float width) {
    const u32 dips = timeline_.dips();
    const DipChoice *now = dip_choice(d, dips);
    ImGui::SetNextItemWidth(width);
    bool changed = false;
    if (ImGui::BeginCombo(d.name.c_str(), now ? now->label.c_str() : "?")) {
        for (const DipChoice &c : d.choices)
            if (ImGui::Selectable(c.label.c_str(), &c == now)) {
                set_dips((dips & ~d.mask) | (c.value & d.mask));
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
}

// Timeline rows hidden ("Hide the rows of...", "Hide all the others"): their
// enemies' sprites go from the Game too, or all but the kept row's. The
// enemies on screen as the frame shown has them; a new one from the next.
void App::sync_enemy_sprites() {
    std::vector<u32> slots;
    const bool only = tl_only_ != 0;
    if (only || !tl_hidden_.empty())
        for (const LivePicture &e : doc_.inspect().enemy_pictures()) {
            const u32 step = timeline_.spawn_step(e.slot, timeline_.current() - 1);
            const u32 key = step ? step : 0xff000000u | static_cast<u32>(e.type);
            if (only ? key == tl_only_ : tl_hidden_.count(key) != 0) slots.push_back(e.slot);
        }
    if (only == sprite_only_ && slots == sprite_slots_) return;
    sprite_only_ = only;
    sprite_slots_ = slots;
    doc_.inspect().set_enemy_sprites(slots, only);
    if (paused_) timeline_.redraw();  // else the next frame shows it
}

void App::set_hidden_layers(u32 mask) {
    hidden_layers_ = mask;
    doc_.inspect().set_hidden_layers(mask);
    if (paused_) timeline_.redraw();  // else the next frame shows it
}

fs::path App::work_dir() const { return work_dir_of(o_); }

// The one patch opened; with none, or with several (their edits are all in
// the document, and saved over the first it would hold the others' too, and
// the same --patch options would no longer open), the set's own.
fs::path App::default_patch_path() const {
    if (o_.patches.size() == 1) return o_.patches.front();
    return work_dir() / (std::string(session_.set.def->name) + ".tadpatch");
}

void App::message(std::string text) {
    std::fprintf(stderr, "%s\n", text.c_str());
    status_ = std::move(text);
    status_until_ = SDL_GetTicks() + 6000;
}

u32 App::pen_colour(const GfxBank &bank, u32 colour, int pen) const {
    const int pens = 1 << bank.layout.planes;
    if (grey_) {
        const u32 v = static_cast<u32>(pen * 255 / (pens - 1));
        return 0xff000000u | (v << 16) | (v << 8) | v;
    }
    const size_t i = bank.palette_base + static_cast<size_t>(colour) * pens + static_cast<size_t>(pen);
    const std::vector<u32> &from = pen_palette_ ? *pen_palette_ : palette_;
    return 0xff000000u | (i < from.size() ? from[i] & 0xffffff : 0);
}

// One tile into an ARGB picture; the transparent pen shows the backdrop.
void App::tile_pixels(int bank, u32 code, u32 colour, u32 *dst, int pitch, bool backdrop, const Recolour *recolour) {
    const GfxBank &b = doc_.banks()[static_cast<size_t>(bank)];
    const int tw = b.layout.width, th = b.layout.height;
    u8 pens[256];
    doc_.read_tile(bank, code, pens);
    u32 lut[16];
    for (int p = 0; p < (1 << b.layout.planes); ++p) {
        lut[p] = pen_colour(b, colour, p);
        if (recolour && *recolour) lut[p] = (*recolour)(colour, p, lut[p]);
    }
    for (int y = 0; y < th; ++y)
        for (int x = 0; x < tw; ++x) {
            const u8 pen = pens[y * tw + x];
            dst[y * pitch + x] = pen == b.transparent ? (backdrop ? kBackdrop : 0u) : lut[pen];
        }
}

void App::open_block(const Block &block) {
    block_ = block;
    const int pens = 1 << doc_.banks()[static_cast<size_t>(block.bank)].layout.planes;
    fg_ = std::min(fg_, pens - 1);
    bg_ = std::min(bg_, pens - 1);
    show_editor_ = true;
    fit_zoom_ = true;
    focus_editor_ = true;
}

void App::select_tile(int bank, u32 code, u32 colour) {
    bank_ = bank;
    colour_ = colour;
    hot_sprite_ = -1;
    // In a font picked: the whole letter.
    const std::optional<TextFont> f = picked_font();
    const u32 n = static_cast<u32>(block_w_ * block_h_);
    if (f && code >= f->first && code < f->first + f->count) {
        const u32 start = f->first + (code - f->first) / n * n;
        Block b = Block::run(bank, start, block_w_, block_h_, block_columns_, colour);
        for (size_t i = 0; i < f->order.size() && i < b.tiles.size(); ++i) b.tiles[i] = start + static_cast<u32>(f->order[i]);
        open_block(b);
    } else {
        open_block(Block::run(bank, code, block_w_, block_h_, block_columns_, colour));
    }
    scroll_to_ = code;
}

std::optional<TextFont> App::picked_font() const {
    if (sheet_font_ < 0) return std::nullopt;
    const std::vector<TextFont> fonts = doc_.inspect().fonts();
    if (sheet_font_ >= static_cast<int>(fonts.size())) return std::nullopt;
    const TextFont &f = fonts[static_cast<size_t>(sheet_font_)];
    if (f.bank != bank_ || f.w != block_w_ || f.h != block_h_ || f.columns != block_columns_) return std::nullopt;
    return f;
}

SheetCells App::sheet_cells() const {
    const std::optional<TextFont> f = picked_font();
    return {block_w_, block_h_, block_columns_, f ? f->order : std::vector<int>{}};
}

std::string App::block_name() const {
    if (block_.tiles.empty()) return "block";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s-%s-%05x", session_.set.def->name,
                  doc_.banks()[static_cast<size_t>(block_.bank)].region.c_str(), block_.tiles.front());
    return buf;
}

u32 App::sheet_from() const {
    const GfxBank &bank = doc_.banks()[static_cast<size_t>(bank_)];
    return std::min(sheet_first_, bank.count ? bank.count - 1 : 0);
}

u32 App::sheet_tiles() const {
    const u32 left = doc_.banks()[static_cast<size_t>(bank_)].count - sheet_from();
    return sheet_count_ ? std::min(sheet_count_, left) : left;
}

PenColour App::pens() const {
    return [this](const GfxBank &bank, u32 colour, int pen) { return pen_colour(bank, colour, pen); };
}

PenColour App::palette_pens(const std::vector<u32> &palette) const {
    return [this, &palette](const GfxBank &bank, u32 colour, int p) -> u32 {
        if (grey_) return pen_colour(bank, colour, p);
        const size_t i = bank.palette_base + static_cast<size_t>(colour) * (1u << bank.layout.planes) + static_cast<size_t>(p);
        return 0xff000000u | (i < palette.size() ? palette[i] & 0xffffff : 0);
    };
}

bool App::read_picture(const fs::path &path, Picture &picture) {
    std::string error;
    if (read_png(path, picture.w, picture.h, picture.px, error)) return true;
    message("not read: " + error);
    return false;
}

void App::write_picture(const fs::path &path, const Picture &picture) {
    if (write_png(path, picture.w, picture.h, picture.px.data(), true))
        message("written " + path.string() + " (" + std::to_string(picture.w) + "x" + std::to_string(picture.h) + ")");
    else
        message("couldn't write " + path.string());
}

void App::report_put(const fs::path &path, const PutResult &r) {
    std::string text = "read " + path.string() + ": ";
    text += r.pixels ? std::to_string(r.pixels) + " pixels changed in " + std::to_string(r.tiles) + (r.tiles == 1 ? " tile" : " tiles")
                     : "nothing changed";
    if (r.outside) text += "; " + std::to_string(r.outside) + " pixels off the tiles left out";
    if (r.clashes) text += "; " + std::to_string(r.clashes) + " pixels of a tile shown twice disagreed (the first kept)";
    message(text);
}

void App::sprites_png_buttons(const std::vector<SpriteInfo> &sprites, const std::string &name,
                              const std::vector<u32> *palette) {
    ImGui::BeginDisabled(sprites.empty());
    if (ImGui::Button("PNG out...")) {
        picture_sprites_ = sprites;
        picture_palette_ = palette ? *palette : std::vector<u32>{};
        ask_path(PathAction::ExportSprites, "Write the sprites as one PNG, put together as the game draws them",
                 work_dir() / (name + ".png"));
    }
    item_tooltip("Transparent pixels get alpha 0");
    ImGui::SameLine();
    if (ImGui::Button("PNG in...")) {
        picture_sprites_ = sprites;
        picture_palette_ = palette ? *palette : std::vector<u32>{};
        ask_path(PathAction::ImportSprites, "Read a PNG of the same size back into the sprites' tiles",
                 work_dir() / (name + ".png"));
    }
    item_tooltip("Each pixel goes to the sprite that shows it, as the nearest pen of its colour");
    ImGui::EndDisabled();
}

bool App::in_group(int index) const {
    return std::any_of(sprite_group_.begin(), sprite_group_.end(), [&](const SpriteInfo &g) { return g.index == index; });
}

void App::pick_sprite(const SpriteInfo &s, bool add) {
    if (add) {
        const auto it = std::find_if(sprite_group_.begin(), sprite_group_.end(),
                                     [&](const SpriteInfo &g) { return g.index == s.index; });
        if (it != sprite_group_.end()) {
            sprite_group_.erase(it);
        } else {
            sprite_group_.push_back(s);
            // The board's order: the first is drawn on top.
            std::sort(sprite_group_.begin(), sprite_group_.end(),
                      [](const SpriteInfo &a, const SpriteInfo &b) { return a.index < b.index; });
        }
        return;
    }
    sprite_group_ = {s};
    bank_ = s.bank;
    colour_ = s.colour % std::max(1u, doc_.banks()[static_cast<size_t>(s.bank)].colours);
    hot_sprite_ = s.index;
    open_block({s.bank, s.w, s.h, s.tiles, colour_});
    if (!s.tiles.empty()) scroll_to_ = s.tiles.front();
}

bool App::open_at_start(const std::string &what) {
    int bank = 0, w = 1, h = 1;
    unsigned code = 0;
    char order = 0;
    const int n = std::sscanf(what.c_str(), "%d:%x:%dx%d%c", &bank, &code, &w, &h, &order);
    if (n < 2 || bank < 0 || bank >= static_cast<int>(doc_.banks().size()) || w < 1 || h < 1) return false;
    block_w_ = std::min(w, 16);
    block_h_ = std::min(h, 16);
    block_columns_ = order == 'c';
    select_tile(bank, code, 0);
    return true;
}

// ---------------------------------------------------------------------------
// Running
// ---------------------------------------------------------------------------

void App::run_game(bool sound) {
    if (paused_ && !step_) {
        step_run_.reset();
        return;
    }
    step_ = false;
    Inputs in;
    if (game_focus_ && !ImGui::GetIO().WantTextInput) {
        const bool *keys = SDL_GetKeyboardState(nullptr);
        for (const auto &[control, sc] : kKeys)
            if (keys[sc] || std::find(script_held_.begin(), script_held_.end(), sc) != script_held_.end()) press(in, control);
    }
    pads_.read(in, doc_.game().uses_trackball());
    if (ball_held_) {
        in.trackball_x[0] += static_cast<int>(ball_dx_);
        in.trackball_y[0] += static_cast<int>(ball_dy_);
        ball_dx_ -= static_cast<int>(ball_dx_);
        ball_dy_ -= static_cast<int>(ball_dy_);
        const SDL_MouseButtonFlags b = SDL_GetMouseState(nullptr, nullptr);
        if (b & SDL_BUTTON_LMASK) in.player[0] |= kButton1;
        if (b & SDL_BUTTON_RMASK) in.player[0] |= kButton2;
    }
    timeline_.advance(in);
    if (sound) push_audio();
    if (recording_) {
        bool full = false;
        doc_.inspect().recorded_demo(&full);
        if (full) stop_recording(true);
    }
    if (step_run_) {
        // There: the script is at the step, or sent it in (a spawn the
        // script goes on from at once, in the same frame).
        const GameState g = doc_.inspect().game_state();
        bool there = step_run_->to ? g.script == step_run_->to : g.script != step_run_->from;
        if (const auto b = timeline_.births().find(timeline_.current() - 1); step_run_->to && b != timeline_.births().end())
            for (const Birth &x : b->second) there |= x.step == step_run_->to;
        const bool gone = g.scene != step_run_->scene || !g.script;
        if (there || gone || ++step_run_->frames > 60 * 120) {
            paused_ = true;
            if (there) {
                scroll_at_ = flash_at_ = step_run_->to ? step_run_->to : g.script;
                flash_until_ = SDL_GetTicks() + 1200;
            } else {
                message(gone ? "The scene ended before the script got there." : "The script didn't get there in two minutes of play.");
            }
            step_run_.reset();
        }
    }
}

void App::go_to(int f) {
    catch_up_ = std::max(f, 0);
    catch_then_ = catch_start_ = -1;
    catch_up();
}

bool App::list_go(int f) {
    if (game_lock_ || f < 0) return false;
    scene_goal_ = -1;
    paused_ = true;
    go_to(f + 1);
    tl_show_now_ = true;
    return true;
}

// A run short enough (as from a snapshot) is done at once; a longer one a
// slice of kCatchUpSlice each editor frame.
void App::rom_changed(int f) {
    if (catching_up() && editing_now()) {
        held_from_ = held_from_ < 0 ? f : std::min(held_from_, f);
        return;
    }
    timeline_.changed_from(f);
}

void App::catch_up() {
    constexpr int kAtOnce = Timeline::kInterval;
    constexpr u64 kCatchUpSlice = 25'000'000;  // ns
    // An edit held back: the run is done (its picture shown), or the edit.
    if (held_from_ >= 0 && (!catching_up() || !editing_now())) {
        timeline_.changed_from(held_from_);
        held_from_ = -1;
    }
    if (timeline_.stale()) {
        if (!catching_up()) catch_up_ = timeline_.current();
        catch_start_ = -1;  // again from where the edit is
    }
    const u64 until = SDL_GetTicksNS() + kCatchUpSlice;
    while (catching_up()) {
        catch_up_ = std::min(catch_up_, timeline_.length());
        if (catch_start_ < 0) catch_start_ = catch_up_ - timeline_.frames_to(catch_up_);
        const bool at_once = timeline_.frames_to(catch_up_) <= kAtOnce;
        while (!timeline_.seek_toward(catch_up_, at_once ? kAtOnce : 4))
            if (!at_once && SDL_GetTicksNS() >= until) return;
        catch_up_ = catch_then_;
        catch_then_ = -1;
        catch_start_ = -1;
    }
}

void App::push_audio() {
    if (!audio_) return;
    const std::vector<s16> &a = doc_.game().audio();
    if (!sound_ || paused_ || a.empty() || playing_code_ >= 0 || playing_sample_ >= 0) return;
    const int frame_bytes = static_cast<int>(a.size() * sizeof(s16));
    const int target = frame_bytes * 3;
    const int queued = SDL_GetAudioStreamQueued(audio_);
    if (queued > target * 4) SDL_ClearAudioStream(audio_);
    const float drift = static_cast<float>(target - queued) / static_cast<float>(target);
    SDL_SetAudioStreamFrequencyRatio(audio_, 1.0f - 0.005f * std::clamp(drift, -1.0f, 1.0f));
    SDL_PutAudioStreamData(audio_, a.data(), frame_bytes);
}

std::optional<fs::path> App::run(int frames, const fs::path &screenshot) {
    open_next_.reset();
    const u64 period = static_cast<u64>(1e9 / doc_.game().video().refresh_hz);
    u64 next = SDL_GetTicksNS();
    bool running = true;
    for (int frame = 0; running; ++frame) {
        if (!script_.empty() && !script_step()) running = false;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) pads_.added(e.gdevice.which);
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED) pads_.removed(e.gdevice.which);
            // The mouse as the trackball: its moves; Esc, or the window
            // left, lets it go.
            if (ball_held_) {
                if (e.type == SDL_EVENT_MOUSE_MOTION) {
                    ball_dx_ += e.motion.xrel;
                    ball_dy_ += e.motion.yrel;
                }
                if ((e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) || e.type == SDL_EVENT_WINDOW_FOCUS_LOST)
                    hold_ball(false);
            }
            // Unsaved edits: ask first.
            if (e.type == SDL_EVENT_QUIT ||
                (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(window_))) {
                pending_open_.reset();
                next_patch_.reset();
                next_alone_ = false;
                if (doc_.modified()) ask_quit_ = true;
                else running = false;
            }
            // A set's zip or folder dropped on the window: open it instead.
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) do_path(PathAction::OpenRoms, fs::path(e.drop.data));
        }
        {
            std::lock_guard lock(dialog_mutex_);
            no_chooser_ |= dialog_failed_;
            dialog_failed_ = false;
            if (dialog_result_) {
                std::snprintf(path_buf_, sizeof path_buf_, "%s", dialog_result_->c_str());
                dialog_result_.reset();
            }
        }

        // An input let go last frame: its edits are one undo step.
        if (end_edit_soon_) {
            doc_.end_edit();
            end_edit_soon_ = false;
        }
        // Graphics edited while the game is paused: its frame is drawn again
        // with them below, so they show without a step.
        if (doc_.sync() && paused_) timeline_.picture_changed();
        // Program bytes undone or redone: the game runs again from its start.
        if (doc_.take_bytes_changed()) rom_changed(0);
        // An edit: the frames from the first that reads what changed run
        // again up to the one on screen; a long run a slice each frame.
        catch_up();
        // Fast (speed_): more frames for each shown, the last one's sound
        // played; a step, a pause or a run to a step stops it.
        if (!catching_up() && !reach_scene()) {
            const int n = paused_ ? 1 : speed_;
            for (int i = 0; i < n; ++i) {
                run_game(i + 1 == n);
                if (paused_) break;
            }
        }
        feed_sound();
        take_trace();
        take_tile_sources();
        if (!catching_up()) {
            palette_ = doc_.inspect().palette();
            // The sprites on screen (boards list unused entries too, off it).
            sprites_ = doc_.inspect().sprites();
            const VideoInfo v = doc_.game().video();
            std::erase_if(sprites_, [&](const SpriteInfo &s) {
                return s.x >= v.width || s.y >= v.height || s.x + s.w * doc_.tile_w(s.bank) <= 0 ||
                       s.y + s.h * doc_.tile_h(s.bank) <= 0;
            });
            sync_enemy_sprites();
        }

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        if (self_test_) self_test_step(frame);
        ImGui::NewFrame();
        draw_ui();
        if (quit_now_ || open_next_) running = false;
        ImGui::Render();
        const ImGuiIO &io = ImGui::GetIO();
        SDL_SetRenderScale(renderer_, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(renderer_, 24, 24, 28, 255);
        SDL_RenderClear(renderer_);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_);
        if (!script_shot_.empty()) {
            save_screenshot(script_shot_);
            script_shot_.clear();
        }
        if (!script_dump_.empty()) {
            dump_windows(script_dump_);
            script_dump_.clear();
        }
        if (frames && frame + 1 >= frames) {
            if (!screenshot.empty()) save_screenshot(screenshot);
            running = false;
        }
        SDL_RenderPresent(renderer_);

        next += period;
        const u64 now = SDL_GetTicksNS();
        if (now < next) SDL_DelayNS(next - now);
        else if (now - next > 4 * period) next = now;
    }
    return quit_now_ ? std::nullopt : open_next_;
}

// ---------------------------------------------------------------------------
// UI scripts (--ui-script): input as a person would give it, line by line.
// ---------------------------------------------------------------------------

bool App::load_script(const fs::path &path, std::string &error) {
    std::ifstream in(path);
    if (!in) {
        error = "can't read " + path.string();
        return false;
    }
    std::string text;
    for (int n = 1; std::getline(in, text); ++n) {
        ScriptLine l;
        l.line = n;
        for (size_t i = 0; i < text.size();) {
            if (std::isspace(static_cast<unsigned char>(text[i]))) {
                ++i;
            } else if (text[i] == '#') {
                break;
            } else if (text[i] == '"') {
                const size_t end = text.find('"', i + 1);
                l.words.push_back(text.substr(i + 1, end == std::string::npos ? std::string::npos : end - i - 1));
                i = end == std::string::npos ? text.size() : end + 1;
            } else {
                size_t end = i;
                while (end < text.size() && !std::isspace(static_cast<unsigned char>(text[end]))) ++end;
                l.words.push_back(text.substr(i, end - i));
                i = end;
            }
        }
        if (!l.words.empty()) script_.push_back(std::move(l));
    }
    if (script_.empty()) {
        error = path.string() + ": no commands";
        return false;
    }
    return true;
}

void App::push_mouse(float x, float y) {
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.windowID = SDL_GetWindowID(window_);
    e.motion.x = x;
    e.motion.y = y;
    SDL_PushEvent(&e);
}

void App::push_button(float x, float y, bool down, bool right, int clicks) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = SDL_GetWindowID(window_);
    e.button.button = static_cast<Uint8>(right ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT);
    e.button.down = down;
    e.button.clicks = static_cast<Uint8>(clicks);
    e.button.x = x;
    e.button.y = y;
    SDL_PushEvent(&e);
}

void App::push_key(const std::string &name, const std::vector<std::string> &mods, bool down) {
    const SDL_Scancode sc = SDL_GetScancodeFromName(name.c_str());
    if (sc == SDL_SCANCODE_UNKNOWN) {
        std::fprintf(stderr, "script: no key named %s\n", name.c_str());
        return;
    }
    SDL_Keymod mod = SDL_KMOD_NONE;
    for (const std::string &m : mods) {
        if (m == "ctrl") mod |= SDL_KMOD_LCTRL;
        else if (m == "shift") mod |= SDL_KMOD_LSHIFT;
        else if (m == "alt") mod |= SDL_KMOD_LALT;
    }
    SDL_Event e{};
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.windowID = SDL_GetWindowID(window_);
    e.key.scancode = sc;
    e.key.key = SDL_GetKeyFromScancode(sc, mod, false);
    // The modifiers go up with the key (ImGui takes them from each event).
    e.key.mod = down ? mod : SDL_KMOD_NONE;
    e.key.down = down;
    SDL_PushEvent(&e);
    // The game reads the keyboard's state, which pushed events don't change.
    std::erase(script_held_, sc);
    if (down) script_held_.push_back(sc);
}

// One frame of the script. Commands (coordinates in the window's pixels, as
// in its screenshots):
//   wait N                     let N frames pass
//   move X Y                   the mouse goes to X Y
//   click X Y [right] [double]
//   drag X1 Y1 X2 Y2 [right] [steps N]
//   press X Y [right] / release X Y [right]   a button down, or up, there
//   key NAME [ctrl] [shift] [alt]   press and let go (SDL key names: A, Return, F5, Left...)
//   hold NAME FRAMES           hold a key (the game's keys reach it once the game was clicked)
//   text "STRING"              type
//   wheel DY [X Y]             scroll (at X Y)
//   screenshot FILE            the window as a PNG, once this frame is drawn
//   windows FILE               each window's name, position and size, as text
//   place NAME X Y [W H]       move (and size) a window, and bring it to the front
//   echo WORDS                 print
//   quit
bool App::script_step() {
    if (script_wait_ > 0) {
        --script_wait_;
        return true;
    }
    if (script_at_ >= script_.size()) return false;
    const ScriptLine &l = script_[script_at_];
    const std::vector<std::string> &w = l.words;
    const std::string &op = w[0];
    const auto num = [&](size_t i) { return i < w.size() ? std::strtof(w[i].c_str(), nullptr) : 0.0f; };
    const auto has = [&](const char *word) { return std::find(w.begin() + 1, w.end(), word) != w.end(); };
    int &ph = script_phase_;
    if (ph == 0) {
        std::string all;
        for (const std::string &x : w) all += (all.empty() ? "" : " ") + x;
        std::printf("script %d: %s\n", l.line, all.c_str());
        std::fflush(stdout);
    }
    bool done = true;
    if (op == "wait") {
        script_wait_ = std::max(static_cast<int>(num(1)), 1) - 1;
    } else if (op == "move") {
        push_mouse(num(1), num(2));
    } else if (op == "press" || op == "release") {
        if (ph == 0) push_mouse(num(1), num(2));
        else push_button(num(1), num(2), op == "press", has("right"), 1);
        done = ph == 1;
    } else if (op == "click") {
        const bool right = has("right"), twice = has("double");
        const float x = num(1), y = num(2);
        if (ph == 0) push_mouse(x, y);
        else push_button(x, y, ph % 2 == 1, right, ph >= 3 ? 2 : 1);
        done = ph == (twice ? 4 : 2);
    } else if (op == "drag") {
        int steps = 10;
        for (size_t i = 5; i + 1 < w.size(); ++i)
            if (w[i] == "steps") steps = std::max(1, std::atoi(w[i + 1].c_str()));
        const bool right = has("right");
        const float x1 = num(1), y1 = num(2), x2 = num(3), y2 = num(4);
        if (ph == 0) {
            push_mouse(x1, y1);
        } else if (ph == 1) {
            push_button(x1, y1, true, right, 1);
        } else if (ph <= steps + 1) {
            const float t = static_cast<float>(ph - 1) / static_cast<float>(steps);
            push_mouse(x1 + (x2 - x1) * t, y1 + (y2 - y1) * t);
        } else {
            push_button(x2, y2, false, right, 1);
        }
        done = ph == steps + 2;
    } else if (op == "key") {
        const std::vector<std::string> mods(w.begin() + std::min<size_t>(2, w.size()), w.end());
        push_key(w.size() > 1 ? w[1] : "", mods, ph == 0);
        done = ph == 1;
    } else if (op == "hold") {
        push_key(w.size() > 1 ? w[1] : "", {}, ph == 0);
        if (ph == 0) script_wait_ = std::max(static_cast<int>(num(2)), 1) - 1;
        done = ph == 1;
    } else if (op == "text") {
        script_text_ = w.size() > 1 ? w[1] : "";
        SDL_Event e{};
        e.type = SDL_EVENT_TEXT_INPUT;
        e.text.windowID = SDL_GetWindowID(window_);
        e.text.text = script_text_.c_str();
        SDL_PushEvent(&e);
    } else if (op == "wheel") {
        if (w.size() >= 4) push_mouse(num(2), num(3));
        SDL_Event e{};
        e.type = SDL_EVENT_MOUSE_WHEEL;
        e.wheel.windowID = SDL_GetWindowID(window_);
        e.wheel.y = num(1);
        SDL_PushEvent(&e);
    } else if (op == "screenshot" && w.size() > 1) {
        script_shot_ = w[1];
    } else if (op == "windows" && w.size() > 1) {
        script_dump_ = w[1];
    } else if (op == "place" && w.size() >= 4) {
        const char *name = w[1].c_str();
        if (!ImGui::FindWindowByName(name)) {
            std::fprintf(stderr, "script %d: no window named %s\n", l.line, name);
            return false;
        }
        ImGui::DockBuilderDockWindow(name, 0);  // out of the dock
        ImGui::SetWindowPos(name, ImVec2(num(2), num(3)));
        if (w.size() >= 6) ImGui::SetWindowSize(name, ImVec2(num(4), num(5)));
        ImGui::SetWindowFocus(name);
    } else if (op == "echo") {
    } else if (op == "quit") {
        return false;
    } else {
        std::fprintf(stderr, "script %d: no such command, or missing words: %s\n", l.line, op.c_str());
        return false;
    }
    if (done) {
        ++script_at_;
        ph = 0;
    } else {
        ++ph;
    }
    return true;
}

void App::dump_windows(const fs::path &path) const {
    FILE *f = std::fopen(path.string().c_str(), "w");
    if (!f) return;
    for (const ImGuiWindow *w : GImGui->Windows) {
        // Docked windows are drawn as children of the dock's.
        if (!w->WasActive || w->Hidden || ((w->Flags & ImGuiWindowFlags_ChildWindow) && !w->DockIsActive)) continue;
        if (w->Flags & ImGuiWindowFlags_NoTitleBar && !w->DockIsActive) continue;  // the dock's own
        std::fprintf(f, "%s\t%.0f %.0f %.0f %.0f%s\n", w->Name, w->Pos.x, w->Pos.y, w->Size.x, w->Size.y,
                     w->Collapsed            ? "\tcollapsed"
                     : !w->DockIsActive      ? ""
                     : w->DockTabIsVisible   ? "\tdocked"
                                             : "\ta tab behind another");
    }
    std::fclose(f);
}

void App::save_screenshot(const fs::path &path) {
    SDL_Surface *s = SDL_RenderReadPixels(renderer_, nullptr);
    if (!s) {
        message(std::string("couldn't read the window: ") + SDL_GetError());
        return;
    }
    SDL_Surface *c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_XRGB8888);
    SDL_DestroySurface(s);
    if (!c) return;
    std::vector<u32> px(static_cast<size_t>(c->w) * c->h);
    for (int y = 0; y < c->h; ++y)
        std::memcpy(&px[static_cast<size_t>(y) * c->w], static_cast<const u8 *>(c->pixels) + static_cast<size_t>(y) * c->pitch,
                    static_cast<size_t>(c->w) * 4);
    if (write_png(path, c->w, c->h, px.data())) message("window: " + path.string());
    SDL_DestroySurface(c);
}

void App::self_test_step(int frame) {
    ImGuiIO &io = ImGui::GetIO();
    const float z = static_cast<float>(zoom_);
    auto at = [&](float px, float py) { io.AddMousePosEvent(canvas_origin_.x + px * z, canvas_origin_.y + py * z); };
    auto differ = [&] {
        const std::vector<u8> now = doc_.read_block(block_);
        int n = 0;
        for (size_t i = 0; i < now.size() && i < self_test_pens_.size(); ++i) n += now[i] != self_test_pens_[i];
        return n;
    };
    if (block_.tiles.empty()) return;
    if (frame == 4) {
        self_test_pens_ = doc_.read_block(block_);
        fg_ = (self_test_pens_[0] + 1) & ((1 << doc_.banks()[static_cast<size_t>(block_.bank)].layout.planes) - 1);
        at(1.5f, 1.5f);
    } else if (frame == 6) {
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    } else if (frame > 6 && frame <= 14) {
        at(1.5f + (frame - 6) * 1.25f, 1.5f + (frame - 6) * 1.25f);  // a diagonal stroke
    } else if (frame == 15) {
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    } else if (frame == 17) {
        std::printf("ui test: painted %d pixels\n", differ());
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_Z, true);
    } else if (frame == 18) {
        io.AddKeyEvent(ImGuiKey_Z, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
    } else if (frame == 20) {
        std::printf("ui test: after Ctrl+Z, %d pixels differ\n", differ());
        std::fflush(stdout);
        // A click on the timeline's first lane (coin1), at frame 3.
        io.AddMousePosEvent(tl_lane0_.x + 3.5f * tl_px_, tl_lane0_.y + tl_lane_h_ * 0.5f);
    } else if (frame == 21) {
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    } else if (frame == 22) {
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    } else if (frame == 24) {
        const std::vector<Press> p = timeline_.presses(0);
        std::printf("ui test: timeline: %s", kLanes[0].name);
        for (const Press &press : p) std::printf(" held at %d for %d", press.start, press.length);
        std::printf(", %d frames, %zu keyframes\n", timeline_.length(), timeline_.keyframes().size());
        // Every layer hidden but the last.
        if (!layers_.empty()) set_hidden_layers(((1u << layers_.size()) - 1) & ~(1u << (layers_.size() - 1)));
        std::fflush(stdout);
    }
}

// ---------------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------------

void App::draw_ui() {
    shortcuts();
    menu_bar();
    dock_space();
    if (show_game_) game_window();
    if (show_tiles_) tiles_window();
    if (show_editor_) editor_window();
    if (show_palette_) palette_window();
    if (show_tilemap_) tilemap_window();
    if (show_sprites_) sprites_window();
    if (show_timeline_) timeline_window();
    if (show_scenes_) scenes_window();
    if (show_enemy_) enemy_window();
    if (show_database_) database_window();
    if (show_sounds_) sounds_window();
    if (show_texts_) texts_window();
    if (show_hud_) hud_window();
    if (show_frames_) frames_window();
    if (show_attract_) attract_window();
    if (show_fades_) fades_window();
    if (show_high_scores_) high_scores_window();
    if (show_players_) players_window();
    if (show_debug_) debug_window();
    if (show_memory_) memory_window();
    if (show_library_) library_window();
    scene_ask_popup();
    path_popup();
    overwrite_popup();
    mod_popup();
    quit_popup();
}

// Save patch on a file that is there and isn't the patch open here.
void App::overwrite_popup() {
    if (overwrite_ask_ && !ImGui::IsPopupOpen("Write over the patch?")) ImGui::OpenPopup("Write over the patch?");
    if (!ImGui::BeginPopupModal("Write over the patch?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (!overwrite_ask_) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::Text("%s is there already, and it isn't the patch open here.\n"
                "Writing over it loses the edits it holds.", overwrite_ask_->string().c_str());
    if (ImGui::Button("Write over it")) {
        const fs::path path = *overwrite_ask_;
        overwrite_ask_.reset();
        patch_known_ = path;
        do_path(PathAction::SavePatch, path);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Save as...")) {
        overwrite_ask_.reset();
        ask_path(PathAction::SavePatch, "Save the edits as a patch (.tadpatch)", patch_path_);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SetItemDefaultFocus();  // Enter loses nothing
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        overwrite_ask_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void App::quit_popup() {
    if (ask_quit_) {
        ImGui::OpenPopup("Edits not saved###quit");
        ask_quit_ = false;
    }
    if (!ImGui::BeginPopupModal("Edits not saved###quit", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    // Quitting, or opening another set (File > Open ROM).
    const bool open = pending_open_.has_value();
    if (open) ImGui::Text("Open %s?", pending_open_->string().c_str());
    ImGui::Text("The edits aren't saved in %s.", patch_path_.filename().string().c_str());
    auto go_on = [&] {
        if (open) open_next_ = pending_open_;
        else quit_now_ = true;
    };
    if (ImGui::Button(open ? "Save and open" : "Save and quit")) {
        do_path(PathAction::SavePatch, patch_path_);
        if (!doc_.modified()) {
            go_on();
        } else {  // not saved (or asked first): nothing goes on
            pending_open_.reset();
            next_patch_.reset();
            next_alone_ = false;
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(open ? "Open without saving" : "Quit without saving")) go_on();
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        pending_open_.reset();
        next_patch_.reset();
        next_alone_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// The windows dock into the main window. Their place at first (and after
// Windows > Reset layout): the game; its tiles over its tilemaps; the editor
// and the scenes as tabs; below, the timeline, and the enemy, the sprites and
// the palette as tabs. A layout of the user's own is kept in --saves.
void App::dock_space() {
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const ImGuiID id = ImHashStr("tadedit dock");
    if (reset_layout_ || !ImGui::DockBuilderGetNode(id)) {
        reset_layout_ = false;
        ImGui::DockBuilderRemoveNode(id);
        ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(id, vp->WorkSize);
        ImGuiID top = 0, bottom = 0, game = 0, rest = 0, mid = 0, right = 0, tiles = 0, maps = 0, timeline = 0, side = 0;
        ImGui::DockBuilderSplitNode(id, ImGuiDir_Down, 0.345f, &bottom, &top);
        ImGui::DockBuilderSplitNode(top, ImGuiDir_Left, 0.34f, &game, &rest);
        ImGui::DockBuilderSplitNode(rest, ImGuiDir_Left, 0.41f, &mid, &right);
        ImGui::DockBuilderSplitNode(mid, ImGuiDir_Up, 0.55f, &tiles, &maps);
        ImGui::DockBuilderSplitNode(bottom, ImGuiDir_Left, 0.615f, &timeline, &side);
        const std::pair<const char *, ImGuiID> places[] = {
            {"Game", game},         {"Tiles", tiles},  {"Tilemaps", maps},   {"Editor", right},  {"Scenes", right}, {"Database", right}, {"Sounds", right}, {"Texts", right}, {"HUD", right}, {"Frames", right}, {"Flow", right}, {"Fades", right}, {"High scores", right}, {"Players", right}, {"Debug", right},
            {"Timeline", timeline}, {"Enemy", side},   {"Sprites", side},    {"Palette", side},  {"Step library", side},
        };
        for (const auto &[name, node] : places) ImGui::DockBuilderDockWindow(name, node);
        ImGui::DockBuilderFinish(id);
    }
    ImGui::DockSpaceOverViewport(id, vp);
}

void App::shortcuts() {
    ImGuiIO &io = ImGui::GetIO();
    // While the game has the keys, the arrows, Space and Alt are its
    // controls, not the UI's: no moving between buttons, pressing one or
    // going to the menus with them.
    // And while a list has them, Up and Down pick its rows (list_key()).
    if (game_focus_ || list_keys_) io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    else io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    list_keys_ = false;
    if (io.WantTextInput) return;
    // Left Ctrl and Z both fire: no undo or redo while the game has the keys
    // (said, as it looks as if the keys did nothing).
    const bool undo = ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z);
    const bool redo = ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) ||
                      ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z);
    if (game_focus_) {
        if (undo || redo)
            message(std::string(undo ? "Ctrl+Z" : "Ctrl+Y") + " went to the game, which has the keys: click another window, then " +
                    (undo ? "undo." : "redo."));
    } else {
        if (undo) undo_step(false);
        if (redo) undo_step(true);
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) do_path(PathAction::SavePatch, patch_path_);
    if (ImGui::IsKeyPressed(ImGuiKey_F3)) go_to(0);
    // P as in tadrecomp, for keyboards whose F keys need Fn.
    if (ImGui::IsKeyPressed(ImGuiKey_F5) || (game_focus_ && ImGui::IsKeyPressed(ImGuiKey_P, false))) paused_ = !paused_;
    if (ImGui::IsKeyPressed(ImGuiKey_F6)) {
        paused_ = true;
        step_ = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F9, false)) speed_ = next_speed(speed_, ImGui::GetIO().KeyShift ? -1 : 1);
    if (!game_focus_ && ImGui::IsKeyPressed(ImGuiKey_X, false)) std::swap(fg_, bg_);
}

void App::menu_bar() {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open ROM..."))
            ask_path(PathAction::OpenRoms, "Open a ROM set: its zip (bloodbro.zip...), or a folder of sets", o_.roms);
        if (ImGui::MenuItem("Open patch..."))
            ask_path(PathAction::OpenPatch, "Open a patch (.tadpatch) on this set's ROMs, in place of the edits here", patch_path_);
        item_tooltip("A set opens with its own patch (%s) when that is there:\nthis opens it with another.",
                     (std::string(session_.set.def->name) + ".tadpatch").c_str());
        if (ImGui::MenuItem("Open without its patch", nullptr, false, !o_.patches.empty())) {
            next_alone_ = true;
            do_path(PathAction::OpenRoms, o_.roms);
        }
        item_tooltip("This set again as the ROMs have it, with no patch. The patch's file stays as it is: Save patch asks before it writes over it.");
        ImGui::Separator();
        if (ImGui::MenuItem("Save patch", "Ctrl+S")) do_path(PathAction::SavePatch, patch_path_);
        if (ImGui::MenuItem("Save patch as..."))
            ask_path(PathAction::SavePatch, "Save the edits as a patch (.tadpatch)",
                     doc_.mod_name().empty() ? patch_path_
                                             : patch_path_.parent_path() / (doc_.mod_file_stem() + ".tadpatch"));
        const bool native = doc_.native();
        if (ImGui::MenuItem("Save as ROM...")) {
            std::snprintf(mod_name_buf_, sizeof mod_name_buf_, "%s", doc_.mod_name().c_str());
            std::snprintf(mod_version_buf_, sizeof mod_version_buf_, "%s", doc_.mod_version().c_str());
            const fs::path zip = zip_suggestion();
            zip_suggested_ = zip.filename().string();
            ask_path(PathAction::SaveRomZip, "Write the ROMs, with the edits, into a zip that plays on its own", zip);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", native ? "Native mode is on: the zip has the PCB's ROM files and, for the room past them,\n"
                                             "maincpu.native and sprites.native. It plays in TAD reComp (its programs, tadedit,\n"
                                             "its libretro core), not on a PCB or in another emulator."
                                           : "One zip named after your mod, with every ROM file of the set and the edits in them:\n"
                                             "the programs play it with --roms alone, with no patch.");
        if (ImGui::MenuItem("Export ROM files...", nullptr, false, !native))
            ask_path(PathAction::ExportRoms, "Write the set's ROM files, with the edits, into the folder",
                     work_dir() / (doc_.mod_name().empty() ? std::string(session_.set.def->name) + "-edited"
                                                           : doc_.mod_file_stem()));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", native ? "Native mode is on: no EPROMs hold this mod. Save as ROM writes a zip TAD reComp plays."
                                           : "The set's ROM files, each on its own in a folder, with the edits in them:\n"
                                             "to burn EPROMs for the board.");
        ImGui::Separator();
        // More room than the PCB's ROMs: a mod for these programs only.
        if (const std::vector<NativeRoom> &room = doc_.native_room(); !room.empty()) {
            bool on = native;
            if (ImGui::MenuItem("Native mode", nullptr, &on)) {
                std::string error;
                if (!doc_.set_native(on, error)) message(error);
                else message(on ? "Native mode on: more room, for a mod that plays only in TAD reComp"
                                : "Native mode off: the ROMs are the PCB's size again");
            }
            if (ImGui::IsItemHovered()) {
                std::string tip = "ROMs bigger than the PCB's, for a mod that plays only in TAD reComp\n"
                                  "and tadedit (it saves as a patch, or with Save as ROM as a zip with .native files):";
                for (const NativeRoom &r : room) tip += "\n- " + r.what;
                tip += "\nOff only while that room is empty. It undoes like an edit.";
                ImGui::SetTooltip("%s", tip.c_str());
            }
        }
        // Two or three pairs of players, in native mode's room.
        if (const std::optional<int> players = doc_.inspect().players()) {
            if (ImGui::BeginMenu("Players", native || *players > 2)) {
                for (const int count : {2, 4, 6}) {
                    const std::string label = count == 2 ? "2 (the game's own)" : std::to_string(count);
                    const bool chosen = ImGui::MenuItem(label.c_str(), nullptr, *players == count, count == 2 || native);
                    if (count > 2)
                        item_tooltip(count == 4 ? "Players 1 and 3 on player 1's side, 2 and 4 on player 2's, each with a score on the HUD."
                                                : "Players 1, 3 and 5 on player 1's side, 2, 4 and 6 on player 2's, each with a score "
                                                  "on the HUD.");
                    if (chosen && count != *players) {
                        ScriptWrites out;
                        std::string error;
                        if (!doc_.inspect().set_players(count, doc_.dumped_region("maincpu"), free_from(), out, error)) {
                            message(error);
                        } else {
                            doc_.begin_edit();
                            for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
                            doc_.end_edit();
                            if (doc_.take_bytes_changed()) rom_changed(0);
                            message(count == 6   ? "Six players: 1, 3 and 5 on player 1's side, 2, 4 and 6 on player 2's"
                                    : count == 4 ? "Four players: 1 and 3 on player 1's side, 2 and 4 on player 2's"
                                                 : "Two players: the program's own again");
                        }
                    }
                }
                ImGui::EndMenu();
            }
            // (Not over its own choices once it is open.)
            if (!native && *players <= 2)
                item_tooltip("Four or six players: 1, 3 and 5 on player 1's side, 2, 4 and 6 on player 2's,\n"
                             "each with a score on the HUD, all on top. Needs native mode (above).");
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Mod name and version...")) {
            std::snprintf(mod_name_buf_, sizeof mod_name_buf_, "%s", doc_.mod_name().c_str());
            std::snprintf(mod_version_buf_, sizeof mod_version_buf_, "%s", doc_.mod_version().c_str());
            open_mod_popup_ = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) {
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&quit);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, doc_.can_undo())) undo_step(false);
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, doc_.can_redo())) undo_step(true);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Game")) {
        ImGui::MenuItem("Pause", "F5, P", &paused_);
        if (ImGui::MenuItem("Step a frame", "F6")) {
            paused_ = true;
            step_ = true;
        }
        if (ImGui::MenuItem("Reset", "F3")) go_to(0);
        if (ImGui::BeginMenu("Speed")) {
            for (const int sp : kSpeeds) {
                const std::string label = std::to_string(sp) + "x" + (sp == 1 ? " (the game's own)" : "");
                if (ImGui::MenuItem(label.c_str(), nullptr, speed_ == sp)) speed_ = sp;
            }
            ImGui::Separator();
            ImGui::TextDisabled("F9: faster, Shift+F9: slower");
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save timeline..."))
            ask_path(PathAction::SaveTimeline, "Save the timeline's inputs (.tadtimeline)", timeline_path_);
        if (ImGui::MenuItem("Load timeline..."))
            ask_path(PathAction::LoadTimeline, "Load a timeline (.tadtimeline)", timeline_path_);
        ImGui::MenuItem("Sound", nullptr, &sound_, audio_ != nullptr);
        // The board's DIP switches: the timeline keeps them, and the game
        // runs again with them.
        if (const std::vector<DipSetting> &dips = doc_.game().dip_settings(); !dips.empty()) {
            ImGui::Separator();
            if (ImGui::BeginMenu("DIP switches")) {
                ImGui::TextDisabled("The game runs again from reset with them;\nthe timeline keeps them (and saves them).");
                for (const DipSetting &d : dips) dip_menu(d);
                ImGui::Separator();
                if (ImGui::MenuItem("All as by default", nullptr, false, timeline_.dips() != timeline_.default_dips()))
                    set_dips(timeline_.default_dips());
                ImGui::EndMenu();
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Windows")) {
        ImGui::MenuItem("Game", nullptr, &show_game_);
        ImGui::MenuItem("Tiles", nullptr, &show_tiles_);
        ImGui::MenuItem("Editor", nullptr, &show_editor_);
        ImGui::MenuItem("Palette", nullptr, &show_palette_);
        ImGui::MenuItem("Tilemaps", nullptr, &show_tilemap_);
        ImGui::MenuItem("Sprites", nullptr, &show_sprites_);
        ImGui::MenuItem("Timeline", nullptr, &show_timeline_);
        ImGui::MenuItem("Scenes", nullptr, &show_scenes_, !doc_.inspect().scenes().empty());
        ImGui::MenuItem("Enemy", nullptr, &show_enemy_, !doc_.inspect().slot_tables().empty());
        if (ImGui::MenuItem("Database", nullptr, &show_database_, !doc_.inspect().catalog_tables().empty()) && show_database_)
            focus_database_ = true;
        ImGui::MenuItem("Sounds", nullptr, &show_sounds_);
        ImGui::MenuItem("Texts", nullptr, &show_texts_, !text_list().empty());
        ImGui::MenuItem("HUD", nullptr, &show_hud_, !hud_parts().parts.empty());
        ImGui::MenuItem("Frames", nullptr, &show_frames_, !frame_list().empty());
        ImGui::MenuItem("Flow", nullptr, &show_attract_, !doc_.inspect().scenes().empty());
        ImGui::MenuItem("High scores", nullptr, &show_high_scores_, !doc_.inspect().scenes().empty());
        ImGui::MenuItem("Players", nullptr, &show_players_, !doc_.inspect().scenes().empty());
        ImGui::MenuItem("Fades", nullptr, &show_fades_, !doc_.inspect().scenes().empty());
        ImGui::MenuItem("Debug", nullptr, &show_debug_, !doc_.inspect().scenes().empty());
        ImGui::MenuItem("Memory", nullptr, &show_memory_);
        ImGui::MenuItem("Step library", nullptr, &show_library_, !doc_.inspect().scenes().empty());
        ImGui::Separator();
        if (ImGui::MenuItem("Reset layout")) reset_layout_ = true;
        ImGui::EndMenu();
    }
    about_menu(session_.set.def);
    ImGui::Separator();
    if (!doc_.mod_name().empty()) {
        ImGui::TextUnformatted((doc_.mod_name() + (doc_.mod_version().empty() ? "" : " " + doc_.mod_version())).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The mod's name and version (File > Mod name and version)");
    }
    ImGui::TextDisabled("%s%s%s", patch_path_.filename().string().c_str(), doc_.native() ? " (native)" : "",
                        doc_.modified() ? " (modified)" : "");
    status_bar();
    ImGui::EndMainMenuBar();
}

// The last message, for a few seconds, at the end of the menu bar (where it
// covers nothing).
void App::status_bar() {
    if (status_.empty() || SDL_GetTicks() > status_until_) return;
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.4f, 1.0f));
    ImGui::TextUnformatted(status_.c_str());
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", status_.c_str());
}

// The game's speed: a click the next (a right click the one before).
void App::speed_button() {
    const std::string label = std::to_string(speed_) + "x##speed";
    if (speed_ > 1) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.6f, 0.3f, 1.0f));
    if (ImGui::Button(label.c_str())) speed_ = next_speed(speed_, 1);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) speed_ = next_speed(speed_, -1);
    if (speed_ > 1) ImGui::PopStyleColor();
    item_tooltip("Speed: %dx, the frames run for each one shown (fast forward; the timeline\n"
                          "keeps every frame). Click (or F9): faster; right click (Shift+F9): slower.",
                          speed_);
}

// The game, with the sprites outlined; clicking one opens it in the editor.
void App::game_window() {
    ImGui::SetNextWindowPos(ImVec2(8 * scale_, 30 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(540 * scale_, 552 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Game", &show_game_)) {
        game_focus_ = false;
        ImGui::End();
        return;
    }
    game_focus_ = ImGui::IsWindowFocused();
    Game &game = doc_.game();
    const VideoInfo v = game.video();
    // The buttons go on to a line more where the window is too narrow for
    // them: none is cut off.
    if (ImGui::Button(paused_ ? "Play" : "Pause")) paused_ = !paused_;
    ImGui::SameLine();
    if (ImGui::Button("Step")) {
        paused_ = true;
        step_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset")) go_to(0);
    ImGui::SameLine();
    speed_button();
    same_line_if_room(button_width(game_lock_ ? "Locked" : "Lock"));
    // Locked, a row picked in a list (Flow, Scenes, the Enemies tab) leaves
    // the frame on Game as it is.
    if (game_lock_) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.45f, 0.1f, 1.0f));
    if (ImGui::Button(game_lock_ ? "Locked" : "Lock")) game_lock_ = !game_lock_;
    if (game_lock_) ImGui::PopStyleColor();
    item_tooltip(game_lock_ ? "Locked: a row picked in Flow, Scenes or the Enemies tab leaves Game on this frame.\n"
                                       "Click: unlock (a pick takes Game to its frame again)."
                                     : "A row picked in Flow, Scenes or the Enemies tab takes Game to its frame.\n"
                                       "Click: lock Game on the frame it shows (the timeline still moves it).");
    same_line_if_room(checkbox_width("Sprite boxes"));
    ImGui::Checkbox("Sprite boxes", &sprite_boxes_);
    // The players can't be hit: the timeline keeps it, and runs again with it.
    if (doc_.inspect().play_aids().shield) {
        same_line_if_room(checkbox_width("Can't be hit"));
        bool shield = timeline_.shield();
        if (ImGui::Checkbox("Can't be hit", &shield)) {
            timeline_.set_shield(shield);
        }
        item_tooltip("Players 1 and 2 blink as just after they come back, and nothing hits them: play a\n"
                              "scene through. The timeline keeps it (and saves it), and runs again with it.");
    }
    // The difficulty (a DIP switch; the others are in the Game menu).
    for (const DipSetting &d : game.dip_settings())
        if (d.name == "Difficulty") {
            same_line_if_room(90 * scale_ + ImGui::GetStyle().ItemInnerSpacing.x + text_width(d.name.c_str()));
            dip_combo(d, 90 * scale_);
            item_tooltip("A DIP switch: how hard the game is. The game runs again from reset with it (where\n"
                                  "a game starts, its rank and the enemy scripts' branches on it change), and the\n"
                                  "timeline keeps it (and saves it). The other switches: Game > DIP switches.");
            break;
        }
    // A trackball game: the mouse can roll it (held till Esc).
    if (game.uses_trackball()) {
        const char *const label = ball_held_ ? "Mouse: trackball (Esc)" : "Mouse as trackball";
        same_line_if_room(button_width(label));
        if (ImGui::Button(label)) hold_ball(true);
        item_tooltip("The mouse rolls player 1's trackball, its left button is fire and its right the "
                              "other button, till Esc. A gamepad's right stick rolls its player's. The timeline "
                              "keeps the rolls (roll lines in its file).");
    }
    // Who has the keys. Played back, they come in where nothing more was
    // played; until then, say so (it looks as if the keys did nothing).
    if ((game_focus_ || ball_held_) && timeline_.played_from(timeline_.current())) {
        const char *const back = "playing the timeline back: keys come in at its end";
        same_line_if_room(text_width(back));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "%s", back);
        item_tooltip("Or Timeline > Record from here, to play from this frame on.");
    } else {
        const char *const keys = ball_held_ ? "the mouse rolls the trackball: Esc lets go"
                                 : game_focus_ ? "keys go to the game" : "click here to play";
        same_line_if_room(text_width(keys));
        ImGui::AlignTextToFramePadding();
        if (game_focus_ && !ball_held_) ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.5f, 1.0f), "%s", keys);
        else ImGui::TextDisabled("%s", keys);
        if (game_focus_ && !ball_held_)
            item_tooltip("The keyboard plays the game (Left Ctrl and Z fire): the editor's own keys, Ctrl+Z\n"
                                  "and Ctrl+Y among them, work again after a click on another window.");
        // The pads go to the game whatever has the keys.
        if (const std::vector<std::string> pads = pads_.names(); !pads.empty()) {
            std::string list;
            for (const std::string &n : pads) list += (list.empty() ? "" : "\n") + n;
            ImGui::SameLine();
            ImGui::TextDisabled("(%zu pad%s)", pads.size(), pads.size() > 1 ? "s" : "");
            item_tooltip("%s\nThe pads play whatever has the keys: the stick and the d-pad move, and "
                                  "the buttons are as the settings file's [gamepad1] to [gamepad4] say (--settings; "
                                  "else a: fire, b: 2, x: 3, back: coin, start: start).", list.c_str());
        }
    }
    // The layers drawn; right-click one to see it alone (again: all).
    if (!layers_.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Layers");
        u32 mask = hidden_layers_;
        const u32 all = (1u << layers_.size()) - 1;
        for (size_t i = 0; i < layers_.size(); ++i) {
            same_line_if_room(checkbox_width(layers_[i].c_str()));
            ImGui::PushID(static_cast<int>(i));
            bool on = !(mask & (1u << i));
            if (ImGui::Checkbox(layers_[i].c_str(), &on)) mask ^= 1u << i;
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) mask = mask == (all & ~(1u << i)) ? 0 : all & ~(1u << i);
            item_tooltip("right-click: this layer alone");
            ImGui::PopID();
        }
        if (mask != hidden_layers_) set_hidden_layers(mask);
    }
    // What the game is doing, on boards that know their game, and what can
    // hit or be hit; the scene's layout as its program ROM has it.
    const GameState g = doc_.inspect().game_state();
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    // The first of a line of these, or after the last where it has the room.
    bool row_began = false;
    const auto in_row = [&](float w) {
        if (row_began) same_line_if_room(w);
        row_began = true;
    };
    if (!scenes.empty()) {
        in_row(checkbox_width("Hit boxes"));
        ImGui::Checkbox("Hit boxes", &hit_boxes_);
        item_tooltip("What can hit or be hit, as the game has it now: enemies red, objects yellow,\n"
                              "with the hits they take.");
        in_row(checkbox_width("Scene layout"));
        ImGui::Checkbox("Scene layout", &layout_);
        item_tooltip("The scene's objects (blue) and where its enemies come in (marks), as the program\n"
                              "ROM has them. Drag one to move it there: the scene has it so when it begins again.");
        in_row(checkbox_width("Enemy moves"));
        ImGui::Checkbox("Enemy moves", &moves_);
        item_tooltip("The enemy picked (a timeline row, a step in the Enemies tab, its mark): the way it went\n"
                              "as the trace of the scene saw it, from where it came in, a numbered mark at each step\n"
                              "of its moves (where the step began) and a ring where it is now.");
        if (moves_) {
            in_row(110 * scale_);
            ImGui::SetNextItemWidth(110 * scale_);
            ImGui::SliderInt("##apart", &moves_apart_, 8, 160, "%d px apart");
            item_tooltip("How far apart its pictures are on its way, in pixels: fewer to the right.\n"
                                  "Ctrl+click to type it.");
        }
    }
    if (!hud_parts().parts.empty()) {
        in_row(checkbox_width("HUD"));
        ImGui::Checkbox("HUD", &hud_on_game_);
        item_tooltip("The HUD's parts (scores, lives, dynamite, the enemy gauge, the credits): drag one to a\n"
                              "place of its own. The program draws it there from then on (the HUD window has them\n"
                              "by row and column).");
    }
    if (!text_list().empty() && !hud_parts().parts.empty()) {
        in_row(checkbox_width("Texts"));
        ImGui::Checkbox("Texts", &texts_on_game_);
        item_tooltip("The texts the program prints that are on screen now (the stage card, the title's lines,\n"
                              "the high score table's header...): drag one to a place of its own. The program prints\n"
                              "it there from then on (the Texts window has them by row and column).");
    }
    if (!g.section.empty()) {
        char now[160];
        if (g.enemies >= 0) std::snprintf(now, sizeof now, "%s, %d of %d enemies left", g.section.c_str(), g.enemies_left, g.enemies);
        else std::snprintf(now, sizeof now, "%s", g.section.c_str());
        in_row(text_width("Now") + ImGui::GetStyle().ItemSpacing.x + text_width(now));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Now");
        ImGui::SameLine();
        ImGui::TextUnformatted(now);
    }

    // While the game runs again to the frame (catch_up()), the picture
    // stays the last one.
    if (!catching_up() || !game_tex_) game_tex_.update(renderer_, v.width, v.height, game.frame());
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    // The cabinet's shape, as large as fits with the margin round it (where
    // what is outside the picture shows), the picture framed.
    const float grow_x = 1.0f + 2.0f * static_cast<float>(margin_x(v)) / static_cast<float>(v.width);
    const float grow_y = 1.0f + 2.0f * static_cast<float>(margin_y(v)) / static_cast<float>(v.height);
    float w = avail.x / grow_x, h = static_cast<float>(w / v.aspect);
    if (h * grow_y > avail.y) {
        h = avail.y / grow_y;
        w = static_cast<float>(h * v.aspect);
    }
    if (w < 16 || h < 16) {
        ImGui::End();
        return;
    }
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("screen", ImVec2(w * grow_x, h * grow_y));
    const ImVec2 origin(corner.x + (w * grow_x - w) / 2, corner.y + (h * grow_y - h) / 2);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(corner, ImVec2(corner.x + w * grow_x, corner.y + h * grow_y), IM_COL32(12, 12, 16, 255));
    // What's drawn over the game stays in the picture and its margin: a box
    // far off it (a hit box, a mark) doesn't cover the buttons above.
    dl->PushClipRect(corner, ImVec2(corner.x + w * grow_x, corner.y + h * grow_y), true);
    add_pixels(dl, game_tex_.id(), origin, ImVec2(origin.x + w, origin.y + h));
    dl->AddRect(ImVec2(origin.x - 1, origin.y - 1), ImVec2(origin.x + w + 1, origin.y + h + 1), IM_COL32(255, 255, 255, 160));
    const float sx = w / v.width, sy = h / v.height;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const SpriteInfo *hovered = nullptr;
    for (const SpriteInfo &s : sprites_) {
        const bool hot = s.index == hot_sprite_, grouped = in_group(s.index);
        if (!sprite_boxes_ && !hot && !grouped) continue;
        const ImVec2 a(origin.x + s.x * sx, origin.y + s.y * sy);
        const ImVec2 b(a.x + s.w * doc_.tile_w(s.bank) * sx, a.y + s.h * doc_.tile_h(s.bank) * sy);
        const ImU32 c = hot ? IM_COL32(255, 220, 0, 255) : grouped ? IM_COL32(60, 220, 255, 230) : IM_COL32(255, 64, 160, 200);
        // The sprite picked and its group (an enemy's parts): thick, with a
        // dark edge, to tell them among the others.
        if (hot || grouped) dl->AddRect(a, b, IM_COL32(0, 0, 0, 220), 0, 0, 4.5f * scale_);
        dl->AddRect(a, b, c, 0, 0, hot || grouped ? 2.5f * scale_ : 1.0f);
    }
    if (hit_boxes_ && !scenes.empty()) {
        // The object picked (in the Objects tab or on the game) is drawn thick.
        u32 hot_slot = 0;
        if (hot_object_ && g.scene >= 0 && g.scene < static_cast<int>(scenes.size()))
            for (const SceneObject &so : scenes[static_cast<size_t>(g.scene)].objects)
                if (so.record == hot_object_) hot_slot = so.slot;
        for (const LiveObject &o : doc_.inspect().live_objects()) {
            const ImVec2 a(origin.x + (o.x - o.half_w) * sx, origin.y + (o.y - o.half_h) * sy);
            const ImVec2 b(origin.x + (o.x + o.half_w) * sx, origin.y + (o.y + o.half_h) * sy);
            const ImU32 c = o.broken                               ? IM_COL32(150, 150, 150, 150)
                            : o.kind == LiveObject::Kind::Enemy ? IM_COL32(255, 70, 60, 230)
                                                                : IM_COL32(255, 210, 0, 220);
            // The enemy picked (its spawn's step) thick too.
            const bool thick = (hot_slot && o.slot == hot_slot) ||
                               (hot_step_ && o.kind == LiveObject::Kind::Enemy &&
                                timeline_.spawn_step(o.slot, timeline_.current() - 1) == hot_step_);
            if (thick) dl->AddRect(a, b, IM_COL32(0, 0, 0, 220), 0, 0, 5.0f * scale_);
            dl->AddRect(a, b, c, 0, 0, thick ? 3.0f * scale_ : 1.0f);
            if (!o.broken && o.kind == LiveObject::Kind::Object) {
                char hits[8];
                std::snprintf(hits, sizeof hits, "%d", o.hp);
                dl->AddText(ImVec2(a.x + 2, a.y + 1), c, hits);
            }
        }
    }
    bool took = false;
    const bool in_scene = g.scene >= 0 && g.scene < static_cast<int>(scenes.size());
    // An enemy or object as the game has it now, under the mouse (the enemy
    // first): pressed and moved a little, it drags where it came from; a
    // click without a move is the sprite's, as ever. An enemy is over the
    // scene's objects in the layout; the marks where enemies come in are
    // over it.
    std::optional<LiveObject> live;
    if (in_scene && !drag_ && ImGui::IsItemHovered()) {
        const auto in = [&](int x0, int y0, int x1, int y1) {
            return mouse.x >= origin.x + x0 * sx && mouse.x < origin.x + x1 * sx && mouse.y >= origin.y + y0 * sy &&
                   mouse.y < origin.y + y1 * sy;
        };
        // An enemy by its picture (the smallest there), or by its box.
        int least = 0;
        for (const LivePicture &p : doc_.inspect().enemy_pictures()) {
            const int area = (p.x1 - p.x0) * (p.y1 - p.y0);
            if (!in(p.x0, p.y0, p.x1, p.y1) || (live && area >= least)) continue;
            least = area;
            live = LiveObject{};
            live->slot = p.slot;
            live->type = p.type;
        }
        for (const LiveObject &o : doc_.inspect().live_objects())
            if (!o.broken && in(o.x - o.half_w, o.y - o.half_h, o.x + o.half_w, o.y + o.half_h) &&
                (o.kind == LiveObject::Kind::Enemy ? !live || live->kind != LiveObject::Kind::Enemy : !live && record_of(o)))
                live = o;
    }
    // A HUD part's box or a text's has the mouse before the scene's layout
    // under it: one press moves one thing.
    if ((hud_on_game_ || (hud_drag_ && hud_drag_->on == ImGui::GetItemID())) && hud_boxes(origin, sx, sy)) took = true;
    if (!took && (texts_on_game_ || (text_drag_ && text_drag_->on == ImGui::GetItemID())) && text_boxes(origin, sx, sy))
        took = true;
    if (layout_ && in_scene)
        scene_layout(scenes, g.scene, origin, sx, sy, live && live->kind == LiveObject::Kind::Enemy, took, &took);
    if (moves_ && in_scene) enemy_moves(g.scene, scenes[static_cast<size_t>(g.scene)], origin, sx, sy);
    if (took) live.reset();
    if (ImGui::IsItemActivated()) live_press_ = live;
    if (live_press_ && !drag_ && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f * scale_)) {
        const LiveObject o = *live_press_;
        live_press_.reset();
        const u32 step = o.kind == LiveObject::Kind::Enemy ? spawn_of(o) : 0, record = step ? 0 : record_of(o);
        if (step || record) start_drag(g.scene, step, record, ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left]);
        else message("That enemy's spawn wasn't found: it came in before the scene's frames traced, or from no step of its script.");
    }
    if (!ImGui::IsItemActive()) live_press_.reset();
    if (drag_ && !in_scene) {
        doc_.end_edit();
        drag_.reset();
    }
    drag_on(sx, sy);
    took |= drag_.has_value();
    // A click on the picture, not a drag.
    const ImVec2 pulled = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
    const bool clicked = ImGui::IsItemDeactivated() && std::fabs(pulled.x) < 4.0f * scale_ && std::fabs(pulled.y) < 4.0f * scale_;
    // The sprite drawn on top: the earliest in the list on most of these boards.
    if (ImGui::IsItemHovered() && !took) {
        for (const SpriteInfo &s : sprites_) {
            const int tw = doc_.tile_w(s.bank), th = doc_.tile_h(s.bank);
            const ImVec2 a(origin.x + s.x * sx, origin.y + s.y * sy);
            if (mouse.x >= a.x && mouse.x < a.x + s.w * tw * sx && mouse.y >= a.y && mouse.y < a.y + s.h * th * sy) {
                hovered = &s;
                break;
            }
        }
    }
    // Over an enemy or object, a click goes to it in the Scenes window (its
    // step, its record); the sprite is in the right-click menu.
    char drags[160] = "";
    if (live && live->kind == LiveObject::Kind::Enemy)
        std::snprintf(drags, sizeof drags, "enemy %02x: click for its step in the Enemies tab\n"
                      "drag: move where it comes in (its spawn's X and Y)", live->type & 0xff);
    else if (live)
        std::snprintf(drags, sizeof drags, "object %02x: click for it in the Objects tab\n"
                      "drag: move it (its record in the scene's layout)", live->type & 0xff);
    if (live && !took) {
        if (hovered)
            ImGui::SetTooltip("%s\nright-click: everything here (sprite %d, the sprites behind it...)", drags, hovered->index);
        else
            ImGui::SetTooltip("%s", drags);
        if (clicked) pick_live(*live);
    } else if (hovered) {
        ImGui::SetTooltip("sprite %d: %dx%d tiles from %05x, colour %u, at %d,%d\nclick to edit it, Ctrl+click to group it\n"
                          "right-click: everything here (the sprites behind it, the enemy...)",
                          hovered->index, hovered->w, hovered->h, hovered->tiles.empty() ? 0 : hovered->tiles.front(),
                          hovered->colour, hovered->x, hovered->y);
        if (clicked) pick_sprite(*hovered, ImGui::GetIO().KeyCtrl);
    }
    // Right-click: a menu of everything under the mouse, front to back.
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        collect_game_picks(origin, sx, sy, mouse);
        if (!game_picks_.empty()) ImGui::OpenPopup("here");
    }
    if (ImGui::BeginPopup("here")) {
        for (size_t i = 0; i < game_picks_.size(); ++i) {
            if (game_picks_[i].separator_before) ImGui::Separator();
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::MenuItem(game_picks_[i].label.c_str())) game_picks_[i].pick();
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    // How far the run to the frame has got.
    if (catching_up()) {
        const int to = catch_up_, start = std::max(catch_start_, 0), at = timeline_.current();
        const float done =
            to > start ? std::clamp(static_cast<float>(at - start) / static_cast<float>(to - start), 0.0f, 1.0f) : 1.0f;
        dl->AddRectFilled(origin, ImVec2(origin.x + w, origin.y + h), IM_COL32(0, 0, 0, 110));
        char text[96];
        std::snprintf(text, sizeof text, "Running the game again: frame %d of %d", at, to);
        const ImVec2 ts = ImGui::CalcTextSize(text);
        const float bw = std::min(w - 8, ts.x + 24), bh = ts.y + 8;
        const ImVec2 a(origin.x + (w - bw) / 2, origin.y + (h - bh) / 2), b(a.x + bw, a.y + bh);
        dl->AddRectFilled(a, b, IM_COL32(20, 20, 28, 230), 3);
        dl->AddRectFilled(a, ImVec2(a.x + bw * done, b.y), IM_COL32(50, 110, 190, 240), 3);
        dl->AddRect(a, b, IM_COL32(255, 255, 255, 120), 3);
        dl->AddText(ImVec2(a.x + (bw - ts.x) / 2, a.y + 4), IM_COL32_WHITE, text);
    }
    dl->PopClipRect();
    ImGui::End();
}

// What is under the mouse on the game, for its right-click menu: the
// sprites (the first drawn on top), and on boards that know their game the
// enemies and objects as the game has them now and, with Scene layout, the
// scene's objects and marks as its ROM has them.
void App::collect_game_picks(ImVec2 origin, float sx, float sy, ImVec2 mouse) {
    game_picks_.clear();
    const auto in = [&](float x0, float y0, float x1, float y1) {
        return mouse.x >= origin.x + x0 * sx && mouse.x < origin.x + x1 * sx && mouse.y >= origin.y + y0 * sy &&
               mouse.y < origin.y + y1 * sy;
    };
    char buf[160];
    bool first = true;
    for (const SpriteInfo &sp : sprites_) {
        const int tw = doc_.tile_w(sp.bank), th = doc_.tile_h(sp.bank);
        if (!in(static_cast<float>(sp.x), static_cast<float>(sp.y), static_cast<float>(sp.x + sp.w * tw),
                static_cast<float>(sp.y + sp.h * th)))
            continue;
        std::snprintf(buf, sizeof buf, "sprite %d: %dx%d tiles from %05x, colour %u%s", sp.index, sp.w, sp.h,
                      sp.tiles.empty() ? 0 : sp.tiles.front(), sp.colour, first ? "  (on top)" : "");
        game_picks_.push_back({buf, [this, sp] { pick_sprite(sp, ImGui::GetIO().KeyCtrl); }, false});
        first = false;
    }
    const GameState g = doc_.inspect().game_state();
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    if (scenes.empty()) return;
    bool sep = !game_picks_.empty();
    for (const LiveObject &o : doc_.inspect().live_objects()) {
        if (!in(static_cast<float>(o.x - o.half_w), static_cast<float>(o.y - o.half_h), static_cast<float>(o.x + o.half_w),
                static_cast<float>(o.y + o.half_h)))
            continue;
        if (o.kind == LiveObject::Kind::Enemy)
            std::snprintf(buf, sizeof buf, "enemy %02x, as the game has it now (slot %05x, %d hit%s)", o.type, o.slot, o.hp,
                          o.hp == 1 ? "" : "s");
        else
            std::snprintf(buf, sizeof buf, "object %02x, as the game has it now (%d hit%s left%s)", o.type, o.hp,
                          o.hp == 1 ? "" : "s", o.broken ? ", broken" : "");
        game_picks_.push_back({buf, [this, o] { pick_live(o); }, sep});
        sep = false;
    }
    if (!layout_ || g.scene < 0 || g.scene >= static_cast<int>(scenes.size())) return;
    const SceneInfo &sc = scenes[static_cast<size_t>(g.scene)];
    const VideoInfo v = doc_.game().video();
    sep = !game_picks_.empty();
    for (const SceneObject &o : sc.objects) {
        if (!o.half_w || o.half_w.value <= 0 || o.half_h.value <= 0) continue;
        const int cx = o.x.value, cy = o.y.value + o.screen_dy;
        if (!in(static_cast<float>(cx - o.half_w.value), static_cast<float>(cy - o.half_h.value),
                static_cast<float>(cx + o.half_w.value), static_cast<float>(cy + o.half_h.value)))
            continue;
        std::snprintf(buf, sizeof buf, "object %02x in the scene's layout (record %05x)", o.type, o.record);
        const u32 record = o.record;
        game_picks_.push_back({buf, [this, record] { pick_object(record); }, sep});
        sep = false;
    }
    // The marks where enemies come in: every spawn at a mark under the mouse.
    const float r = 7.0f * scale_;
    for (const SpawnStep &st : sc.steps) {
        if (st.kind != SpawnStep::Kind::Spawn || !st.x) continue;
        const float x = static_cast<float>(std::clamp(st.x.value, 2 - margin_x(v), v.width + margin_x(v) - 3));
        const float y = static_cast<float>(std::clamp(st.y.value + st.screen_dy, 2 - margin_y(v), v.height + margin_y(v) - 3));
        if (std::fabs(mouse.x - (origin.x + x * sx)) > r || std::fabs(mouse.y - (origin.y + y * sy)) > r) continue;
        std::snprintf(buf, sizeof buf, "enemy %02x comes in here (step %05x)%s", st.type.value, st.at, st.hidden ? ", hidden" : "");
        const u32 at = st.at;
        game_picks_.push_back({buf, [this, at] {
                                   scene_pick_ = -1;
                                   pick_spawn(at);
                               },
                               sep});
        sep = false;
    }
}

// A thing on the game as the game has it now: an enemy's spawn in the Enemy
// window, an object in the Objects tab.
void App::pick_live(const LiveObject &o) {
    scene_pick_ = -1;
    if (o.kind == LiveObject::Kind::Object) {
        if (const u32 record = record_of(o)) pick_object(record);
        return;
    }
    if (const u32 at = spawn_of(o)) pick_spawn(at);
    else message("That enemy's spawn wasn't found: it came in before the scene's frames traced, or from no step of its script.");
}

// The step an enemy on screen came in from (0: none found): as the
// timeline saw it come in, else by tracing the scene: the slot's life now
// and the moves it came in with.
u32 App::spawn_of(const LiveObject &o) {
    const GameState g = doc_.inspect().game_state();
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    if (g.scene < 0 || g.scene >= static_cast<int>(scenes.size())) return 0;
    if (const u32 at = timeline_.spawn_step(o.slot, timeline_.current() - 1))
        for (const SpawnStep &st : scenes[static_cast<size_t>(g.scene)].steps)
            if (st.at == at) return at;
    const std::vector<SlotTable> tables = doc_.inspect().slot_tables();
    if (tables.empty() || o.slot < tables[0].base || !tables[0].stride) return 0;
    const int slot = static_cast<int>((o.slot - tables[0].base) / tables[0].stride);
    if (traced_.scene != g.scene || traced_.stale) trace_scene(g.scene);
    const SceneInfo &sc = scenes[static_cast<size_t>(g.scene)];
    const int f = timeline_.current() - 1;
    for (const SlotLife &l : traced_.lives) {
        if (l.table != 0 || l.slot != slot || l.first > f || (l.last >= 0 && l.last < f)) continue;
        for (const SpawnStep &st : sc.steps)
            if (st.kind == SpawnStep::Kind::Spawn && st.moves == l.origin) return st.at;
    }
    return 0;
}

// The record in the scene's layout of an object on screen (0: none).
u32 App::record_of(const LiveObject &o) const {
    const GameState g = doc_.inspect().game_state();
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    if (o.kind != LiveObject::Kind::Object || g.scene < 0 || g.scene >= static_cast<int>(scenes.size())) return 0;
    for (const SceneObject &so : scenes[static_cast<size_t>(g.scene)].objects)
        if (so.slot == o.slot) return so.record;
    return 0;
}

// A drag on the game begins, from `from` on the screen: of where an enemy
// comes in (`step`), or of a scene's object (`record`; a tile object by
// whole cells, its cells with it). One undo step.
void App::start_drag(int scene, u32 step, u32 record, ImVec2 from) {
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) return;
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    Drag d;
    d.scene = scene;
    d.from = from;
    for (const SpawnStep &st : sc.steps)
        if (step && st.at == step) {
            d.x = st.x;
            d.y = st.y;
            d.read_at = spawn_read_at(scene, st, true);
        }
    for (size_t i = 0; i < sc.objects.size(); ++i) {
        const SceneObject &so = sc.objects[i];
        if (!record || so.record != record) continue;
        d.x = so.x;
        d.y = so.y;
        if (so.tiles) {
            d.tile_object = static_cast<int>(i);
            const std::span<const u8> rom = doc_.region("maincpu");
            d.program.assign(rom.begin(), rom.end());
        }
    }
    if (!d.x || !d.y) return;
    drag_ = std::move(d);
    doc_.begin_edit();
    scene_pick_ = -1;
    if (step) pick_spawn(step);
    if (record) pick_object(record);
}

// A drag on the game goes on, what it took moved as far as the mouse from
// where it was pressed; it ends with the press. The game runs again from
// the first frame that reads what changed.
void App::drag_on(float sx, float sy) {
    if (!drag_) return;
    if (!ImGui::IsItemActive()) {
        doc_.end_edit();
        drag_.reset();
        return;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int dx = static_cast<int>(std::lround((mouse.x - drag_->from.x) / sx));
    const int dy = static_cast<int>(std::lround((mouse.y - drag_->from.y) / sy));
    if (drag_->tile_object < 0) {
        set_rom(drag_->x, drag_->x.value + dx, drag_->scene, drag_->read_at);
        set_rom(drag_->y, drag_->y.value + dy, drag_->scene, drag_->read_at);
        return;
    }
    // A tile object: by whole cells, from the program ROM as it was.
    const int cx = static_cast<int>(std::lround(dx / 16.0)), cy = static_cast<int>(std::lround(dy / 16.0));
    if (cx == drag_->cells_x && cy == drag_->cells_y) return;
    drag_->cells_x = cx;
    drag_->cells_y = cy;
    ScriptWrites w;
    std::string error;
    if (!doc_.inspect().move_tile_object(drag_->scene, drag_->tile_object, dx, dy, drag_->program, w, error)) {
        message(error);
        doc_.end_edit();
        drag_.reset();
        return;
    }
    for (const ScriptWrites::Write &k : w.writes) doc_.write_bytes("maincpu", k.address, k.bytes);
    if (!doc_.take_bytes_changed()) return;
    // From where the scene comes, or where the map it moved in comes first.
    int from = first_frame_of(drag_->scene, drag_->scene);
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    for (const SceneInfo &sc : scenes)
        for (const SceneMap &m : sc.maps) {
            int owner = -1, last = -1;
            if (!w.writes.empty() && m.address == w.writes.front().address &&
                scene_map(scenes, drag_->scene, m.layer, &owner, &last))
                from = std::min(from, first_frame_of(owner, last));
        }
    rom_changed(from);
    traced_.stale = true;
}

// Every tile of a bank, in the colour chosen; clicking one opens it (or a
// block of tiles from it) in the editor.
void App::tiles_window() {
    ImGui::SetNextWindowPos(ImVec2(556 * scale_, 30 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(420 * scale_, 300 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Tiles", &show_tiles_)) {
        ImGui::End();
        return;
    }
    const std::vector<GfxBank> &banks = doc_.banks();
    if (ImGui::BeginCombo("Bank", banks[static_cast<size_t>(bank_)].name.c_str())) {
        for (size_t i = 0; i < banks.size(); ++i) {
            char label[96];
            std::snprintf(label, sizeof label, "%s (%u tiles, %dx%d)", banks[i].name.c_str(), banks[i].count,
                          banks[i].layout.width, banks[i].layout.height);
            if (ImGui::Selectable(label, static_cast<int>(i) == bank_)) {
                bank_ = static_cast<int>(i);
                colour_ = 0;
                sheet_first_ = sheet_count_ = 0;
                sheet_font_ = -1;
            }
        }
        ImGui::EndCombo();
    }
    const GfxBank &bank = banks[static_cast<size_t>(bank_)];
    int colour = static_cast<int>(colour_);
    ImGui::SetNextItemWidth(120 * scale_);
    if (ImGui::InputInt("Colour", &colour)) colour_ = static_cast<u32>(std::clamp(colour, 0, static_cast<int>(bank.colours) - 1));
    item_tooltip("The palette row the tiles are shown in here: a way to look at them, the game isn't changed.\n"
                 "(What colours a row has: the Palette window, its Save... and Load...)");
    ImGui::SameLine();
    ImGui::Checkbox("Grey", &grey_);
    ImGui::SetNextItemWidth(120 * scale_);
    ImGui::SliderInt("Per row", &columns_, 4, 64);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100 * scale_);
    ImGui::SliderInt("Zoom", &sheet_zoom_, 1, 8);
    ImGui::SetNextItemWidth(80 * scale_);
    ImGui::InputInt("W", &block_w_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80 * scale_);
    ImGui::InputInt("H", &block_h_);
    block_w_ = std::clamp(block_w_, 1, 16);
    block_h_ = std::clamp(block_h_, 1, 16);
    ImGui::SameLine();
    ImGui::Checkbox("Down columns", &block_columns_);
    item_tooltip("How a block of tiles is numbered: across rows, or down columns (Blood Bros. sprites)");
    ImGui::SetNextItemWidth(120 * scale_);
    if (ImGui::InputScalar("Go to", ImGuiDataType_U32, &goto_code_, nullptr, nullptr, "%05X",
                           ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_EnterReturnsTrue))
        select_tile(bank_, std::min(goto_code_, bank.count ? bank.count - 1 : 0), colour_);
    // A font, or a run of tiles, for the sheet PNG.
    const std::vector<TextFont> fonts = doc_.inspect().fonts();
    if (!fonts.empty()) {
        ImGui::SetNextItemWidth(150 * scale_);
        const bool font_ok = sheet_font_ >= 0 && sheet_font_ < static_cast<int>(fonts.size());
        if (ImGui::BeginCombo("Font", font_ok ? fonts[static_cast<size_t>(sheet_font_)].name.c_str() : "none")) {
            if (ImGui::Selectable("none", !font_ok)) {
                sheet_font_ = -1;
                sheet_first_ = sheet_count_ = 0;
            }
            for (size_t i = 0; i < fonts.size(); ++i) {
                const TextFont &f = fonts[i];
                if (ImGui::Selectable(f.name.c_str(), static_cast<int>(i) == sheet_font_)) {
                    sheet_font_ = static_cast<int>(i);
                    sheet_first_ = f.first;
                    sheet_count_ = f.count;
                    block_w_ = f.w;
                    block_h_ = f.h;
                    block_columns_ = f.columns;
                    bank_ = f.bank;
                    select_tile(f.bank, f.first, colour_);
                }
                item_tooltip("Tiles %X-%X, %d x %d a letter%s: %s", f.first, f.first + f.count - 1, f.w, f.h,
                                      f.columns ? " (down columns)" : "", f.letters.c_str());
            }
            ImGui::EndCombo();
        }
        item_tooltip("Picks the text bank's font for the sheet PNG: its tiles (From, Count) in letters of "
                              "W x H. The Texts window has the strings the game prints with it.");
        ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(90 * scale_);
    if (ImGui::InputScalar("From", ImGuiDataType_U32, &sheet_first_, nullptr, nullptr, "%05X",
                           ImGuiInputTextFlags_CharsHexadecimal))
        sheet_font_ = -1;
    item_tooltip("The sheet PNG's first tile (hex)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90 * scale_);
    if (ImGui::InputScalar("Count", ImGuiDataType_U32, &sheet_count_, nullptr, nullptr, "%X",
                           ImGuiInputTextFlags_CharsHexadecimal))
        sheet_font_ = -1;
    item_tooltip("How many tiles the sheet PNG has (hex; 0: to the bank's end)");
    {
        const u32 first = sheet_from(), count = sheet_tiles();
        const bool whole = first == 0 && count == bank.count && block_w_ == 1 && block_h_ == 1;
        char name[128];
        if (whole)
            std::snprintf(name, sizeof name, "%s-%s-sheet-c%u.png", session_.set.def->name, bank.region.c_str(), colour_);
        else
            std::snprintf(name, sizeof name, "%s-%s-%05x-%x-%dx%d%s-c%u.png", session_.set.def->name,
                          bank.region.c_str(), first, count, block_w_, block_h_, block_columns_ ? "c" : "", colour_);
        char what[160];
        std::snprintf(what, sizeof what, "tiles %X-%X of %s as one PNG, in colour %u, %d x %d a cell%s, %d cells a row",
                      first, first + count - 1, bank.name.c_str(), colour_, block_w_, block_h_,
                      block_columns_ ? " (down columns)" : "", columns_);
        if (ImGui::Button("Sheet PNG out...")) ask_path(PathAction::ExportSheet, std::string("Write ") + what, work_dir() / name);
        item_tooltip("Tiles From, Count of them, as one picture: in cells of W x H tiles (a font's letters; "
                              "Down columns as the editor opens them), Per row cells a row, in the Colour");
        ImGui::SameLine();
        if (ImGui::Button("Sheet PNG in..."))
            ask_path(PathAction::ImportSheet, std::string("Read back ") + what + " (as written)", work_dir() / name);
        item_tooltip("The same From, Count, W, H and Per row as written. Colours go to the nearest pen of the "
                              "colour; only tiles that change are written");
    }

    const int tw = bank.layout.width, th = bank.layout.height, z = sheet_zoom_;
    const int rows = static_cast<int>((bank.count + static_cast<u32>(columns_) - 1) / static_cast<u32>(columns_));
    ImGui::BeginChild("sheet", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    if (scroll_to_) {
        ImGui::SetScrollY(static_cast<float>((*scroll_to_ / static_cast<u32>(columns_)) * th * z) -
                          ImGui::GetWindowHeight() / 3);
        scroll_to_.reset();
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float sheet_w = static_cast<float>(columns_ * tw * z), sheet_h = static_cast<float>(rows * th * z);
    ImGui::InvisibleButton("tiles", ImVec2(std::max(sheet_w, 1.0f), std::max(sheet_h, 1.0f)));
    const bool hovered = ImGui::IsItemHovered();
    const int first_row = std::max(0, static_cast<int>(ImGui::GetScrollY()) / (th * z));
    const int n_rows = std::min(rows - first_row, static_cast<int>(ImGui::GetWindowHeight()) / (th * z) + 2);
    if (n_rows > 0) {
        const int pw = columns_ * tw, ph = n_rows * th;
        sheet_px_.assign(static_cast<size_t>(pw) * ph, kBackdrop);
        for (int r = 0; r < n_rows; ++r)
            for (int c = 0; c < columns_; ++c) {
                const u32 code = static_cast<u32>((first_row + r) * columns_ + c);
                if (code >= bank.count) break;
                tile_pixels(bank_, code, colour_, &sheet_px_[static_cast<size_t>(r * th) * pw + c * tw], pw, true);
            }
        sheet_tex_.update(renderer_, pw, ph, sheet_px_.data());
        const ImVec2 a(origin.x, origin.y + static_cast<float>(first_row * th * z));
        add_pixels(ImGui::GetWindowDrawList(), sheet_tex_.id(), a,
                   ImVec2(a.x + static_cast<float>(pw * z), a.y + static_cast<float>(ph * z)));
    }
    // The open block's tiles.
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (block_.bank == bank_) {
        for (u32 code : block_.tiles) {
            const float x = origin.x + static_cast<float>((code % columns_) * tw * z);
            const float y = origin.y + static_cast<float>((code / columns_) * th * z);
            dl->AddRect(ImVec2(x, y), ImVec2(x + tw * z, y + th * z), IM_COL32(255, 220, 0, 255));
        }
    }
    if (hovered) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const int c = static_cast<int>((m.x - origin.x) / (tw * z)), r = static_cast<int>((m.y - origin.y) / (th * z));
        const u32 code = static_cast<u32>(r * columns_ + c);
        if (c >= 0 && c < columns_ && code < bank.count) {
            ImGui::SetTooltip("tile %05X", code);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) select_tile(bank_, code, colour_);
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

namespace {

// Pixels from (x0,y0) to (x1,y1).
template <class F>
void line(int x0, int y0, int x1, int y1, F &&plot) {
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while (true) {
        plot(x0, y0);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) err += dy, x0 += sx;
        if (e2 <= dx) err += dx, y0 += sy;
    }
}

void flood(std::vector<u8> &pens, int w, int h, int x, int y, u8 pen) {
    const u8 from = pens[static_cast<size_t>(y) * w + x];
    if (from == pen) return;
    std::vector<std::pair<int, int>> stack{{x, y}};
    while (!stack.empty()) {
        auto [cx, cy] = stack.back();
        stack.pop_back();
        if (cx < 0 || cy < 0 || cx >= w || cy >= h || pens[static_cast<size_t>(cy) * w + cx] != from) continue;
        pens[static_cast<size_t>(cy) * w + cx] = pen;
        stack.push_back({cx + 1, cy});
        stack.push_back({cx - 1, cy});
        stack.push_back({cx, cy + 1});
        stack.push_back({cx, cy - 1});
    }
}

}  // namespace

// The open block as one picture, its pens, and the tools.
void App::editor_window() {
    ImGui::SetNextWindowPos(ImVec2(984 * scale_, 30 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(608 * scale_, 552 * scale_), ImGuiCond_FirstUseEver);
    if (focus_editor_) {
        ImGui::SetNextWindowFocus();
        focus_editor_ = false;
        focus_scenes_ = false;
    }
    if (!ImGui::Begin("Editor", &show_editor_)) {
        ImGui::End();
        return;
    }
    if (block_.tiles.empty()) {
        ImGui::TextWrapped("Open tiles to edit: click a tile in Tiles, a sprite in the game or in Sprites, or a cell "
                           "in Tilemaps.");
        ImGui::End();
        return;
    }
    const GfxBank &bank = doc_.banks()[static_cast<size_t>(block_.bank)];
    const int tw = bank.layout.width, th = bank.layout.height;
    const int bw = block_.w * tw, bh = block_.h * th, pens_n = 1 << bank.layout.planes;
    std::vector<u8> pens = doc_.read_block(block_);

    std::string codes;
    for (size_t i = 0; i < block_.tiles.size() && i < 8; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%s%05X", i ? " " : "", block_.tiles[i]);
        codes += buf;
    }
    if (block_.tiles.size() > 8) codes += " ...";
    ImGui::Text("%s, %dx%d tiles: %s", bank.name.c_str(), block_.w, block_.h, codes.c_str());

    int colour = static_cast<int>(block_.colour);
    ImGui::SetNextItemWidth(110 * scale_);
    if (ImGui::InputInt("Colour", &colour))
        block_.colour = static_cast<u32>(std::clamp(colour, 0, static_cast<int>(bank.colours) - 1));
    item_tooltip("The palette row the picture is shown in here: a way to look at it, the game isn't changed.\n"
                 "(What colours a row has: the Palette window, its Save... and Load...)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110 * scale_);
    ImGui::SliderInt("Zoom", &zoom_, 1, 32);
    ImGui::SameLine();
    ImGui::Checkbox("Grid", &grid_);

    ImGui::RadioButton("Pencil", &tool_, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Fill", &tool_, 1);
    ImGui::SameLine();
    ImGui::RadioButton("Pick", &tool_, 2);
    ImGui::SameLine();
    ImGui::TextDisabled("left: pen %d, right: pen %d (X swaps)", fg_, bg_);

    // Whole-block operations.
    auto transform = [&](auto &&f) {
        std::vector<u8> out(pens.size());
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x) out[static_cast<size_t>(y) * bw + x] = pens[f(x, y)];
        doc_.write_block(block_, out);
    };
    if (ImGui::Button("Flip H")) transform([&](int x, int y) { return static_cast<size_t>(y) * bw + (bw - 1 - x); });
    ImGui::SameLine();
    if (ImGui::Button("Flip V")) transform([&](int x, int y) { return static_cast<size_t>(bh - 1 - y) * bw + x; });
    ImGui::SameLine();
    if (ImGui::Button("Copy")) {
        clip_ = pens;
        clip_w_ = bw;
        clip_h_ = bh;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(clip_.empty());
    if (ImGui::Button("Paste")) {
        std::vector<u8> out = pens;
        for (int y = 0; y < std::min(bh, clip_h_); ++y)
            for (int x = 0; x < std::min(bw, clip_w_); ++x)
                out[static_cast<size_t>(y) * bw + x] = static_cast<u8>(clip_[static_cast<size_t>(y) * clip_w_ + x] & (pens_n - 1));
        doc_.write_block(block_, out);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Clear"))
        doc_.write_block(block_, std::vector<u8>(pens.size(), static_cast<u8>(bank.transparent >= 0 ? bank.transparent : 0)));
    ImGui::SameLine();
    if (ImGui::Button("PNG out..."))
        ask_path(PathAction::ExportPng, "Write the block as a PNG (transparent pen: alpha 0)", work_dir() / (block_name() + ".png"));
    ImGui::SameLine();
    if (ImGui::Button("PNG in..."))
        ask_path(PathAction::ImportPng, "Read a PNG of the block's size; colours go to the nearest pen",
                 work_dir() / (block_name() + ".png"));

    // Pens of the colour.
    for (int p = 0; p < pens_n; ++p) {
        if (p) ImGui::SameLine();
        const u32 c = pen_colour(bank, block_.colour, p);
        const ImVec4 col(((c >> 16) & 0xff) / 255.0f, ((c >> 8) & 0xff) / 255.0f, (c & 0xff) / 255.0f, 1.0f);
        char id[16];
        std::snprintf(id, sizeof id, "pen%d", p);
        ImGui::PushID(p);
        const bool sel = p == fg_ || p == bg_;
        if (sel) ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f * scale_);
        if (ImGui::ColorButton(id, col, ImGuiColorEditFlags_NoTooltip, ImVec2(22 * scale_, 22 * scale_))) fg_ = p;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) bg_ = p;
        if (sel) ImGui::PopStyleVar();
        item_tooltip("pen %d%s: #%06X", p, p == bank.transparent ? " (transparent)" : "", c & 0xffffff);
        ImGui::PopID();
    }

    // The canvas.
    block_px_.resize(static_cast<size_t>(bw) * bh);
    for (int i = 0; i < bw * bh; ++i)
        block_px_[static_cast<size_t>(i)] = pens[static_cast<size_t>(i)] == bank.transparent ? 0u : pen_colour(bank, block_.colour, pens[static_cast<size_t>(i)]);
    block_tex_.update(renderer_, bw, bh, block_px_.data());
    ImGui::BeginChild("canvas", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    if (fit_zoom_) {
        fit_zoom_ = false;
        const ImVec2 room = ImGui::GetContentRegionAvail();
        zoom_ = std::clamp(static_cast<int>(std::min(room.x / static_cast<float>(bw), room.y / static_cast<float>(bh))), 1, 12);
    }
    const float z = static_cast<float>(zoom_);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    canvas_origin_ = origin;
    ImGui::InvisibleButton("pixels", ImVec2(bw * z, bh * z), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + bw * z, origin.y + bh * z);
    dl->AddRectFilled(origin, end, im_colour(kBackdrop));
    add_pixels(dl, block_tex_.id(), origin, end);
    if (grid_ && zoom_ >= 6) {
        for (int x = 1; x < bw; ++x)
            dl->AddLine(ImVec2(origin.x + x * z, origin.y), ImVec2(origin.x + x * z, end.y),
                        x % tw ? IM_COL32(255, 255, 255, 28) : IM_COL32(255, 255, 255, 90));
        for (int y = 1; y < bh; ++y)
            dl->AddLine(ImVec2(origin.x, origin.y + y * z), ImVec2(end.x, origin.y + y * z),
                        y % th ? IM_COL32(255, 255, 255, 28) : IM_COL32(255, 255, 255, 90));
    }
    const ImVec2 m = ImGui::GetIO().MousePos;
    const int px = static_cast<int>(std::floor((m.x - origin.x) / z)), py = static_cast<int>(std::floor((m.y - origin.y) / z));
    const bool inside = px >= 0 && py >= 0 && px < bw && py < bh;
    if (ImGui::IsItemHovered() && inside)
        ImGui::SetTooltip("%d,%d: pen %d (tile %05X)", px, py, pens[static_cast<size_t>(py) * bw + px],
                          block_.tiles[static_cast<size_t>((py / th) * block_.w + px / tw)]);
    const bool left = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const u8 pen = static_cast<u8>(left ? fg_ : bg_);
    if (tool_ == 0) {
        if (ImGui::IsItemActivated()) {
            doc_.begin_edit();
            last_x_ = px;
            last_y_ = py;
        }
        if (ImGui::IsItemActive() && (inside || last_x_ >= 0)) {
            const int lx = last_x_ >= 0 ? last_x_ : px, ly = last_y_ >= 0 ? last_y_ : py;
            line(lx, ly, px, py, [&](int x, int y) {
                if (x >= 0 && y >= 0 && x < bw && y < bh) pens[static_cast<size_t>(y) * bw + x] = pen;
            });
            doc_.write_block(block_, pens);
            last_x_ = px;
            last_y_ = py;
        }
        if (ImGui::IsItemDeactivated()) {
            doc_.end_edit();
            last_x_ = last_y_ = -1;
        }
    } else if (inside && (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right))) {
        const bool right = ImGui::IsItemClicked(ImGuiMouseButton_Right);
        if (tool_ == 1) {
            flood(pens, bw, bh, px, py, static_cast<u8>(right ? bg_ : fg_));
            doc_.write_block(block_, pens);
        } else {
            (right ? bg_ : fg_) = pens[static_cast<size_t>(py) * bw + px];
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

void App::palette_window() {
    ImGui::SetNextWindowPos(ImVec2(1290 * scale_, 590 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(302 * scale_, 300 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Palette", &show_palette_)) {
        ImGui::End();
        return;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("As the game has it now. Click a colour of the open bank: the Editor shows the tiles in its row and "
                       "draws with it (the game isn't changed). To change the colours themselves: Save..., edit the file, Load...");
    ImGui::PopStyleColor();
    {
        const std::string stem = std::string(session_.set.def->name) + "-palette";
        if (ImGui::Button("Save..."))
            ask_path(PathAction::ExportPalette, "Write the palette as it is now: a .png of 16 squares a row, or a .gpl",
                     work_dir() / (stem + ".png"));
        item_tooltip("A .gpl is a GIMP palette (GIMP, Aseprite, Krita)");
        ImGui::SameLine();
        const bool can = doc_.inspect().palette_source().kind != PaletteSource::Kind::None;
        ImGui::BeginDisabled(!can);
        if (ImGui::Button("Load..."))
            ask_path(PathAction::ImportPalette,
                     "Read a palette (.png or .gpl) into the ROMs, at the frame it was saved at", work_dir() / (stem + ".png"));
        ImGui::EndDisabled();
        item_tooltip("%s", can ? "Colours that differ from the palette now are written where the ROMs keep them; "
                                          "load it at the frame you saved it at (the palette changes with the scene)"
                                        : "This board's palette can't be changed in its ROMs");
    }
    const GfxBank &bank = doc_.banks()[static_cast<size_t>(bank_)];
    const u32 per = 1u << bank.layout.planes;
    ImGui::BeginChild("pens", ImVec2(0, 0), ImGuiChildFlags_None);
    const float cell = std::floor(std::max(6.0f, (ImGui::GetContentRegionAvail().x - 2) / 16));
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const int rows = static_cast<int>((palette_.size() + 15) / 16);
    ImGui::InvisibleButton("palette", ImVec2(cell * 16, cell * rows));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < palette_.size(); ++i) {
        const ImVec2 a(origin.x + (i % 16) * cell, origin.y + static_cast<float>(i / 16) * cell);
        dl->AddRectFilled(a, ImVec2(a.x + cell - 1, a.y + cell - 1), im_colour(palette_[i]));
    }
    // The open bank's colour.
    const u32 first = bank.palette_base + colour_ * per;
    for (u32 i = first; i < first + per && i < palette_.size(); ++i) {
        const ImVec2 a(origin.x + (i % 16) * cell, origin.y + static_cast<float>(i / 16) * cell);
        dl->AddRect(a, ImVec2(a.x + cell, a.y + cell), IM_COL32(255, 220, 0, 255));
    }
    if (ImGui::IsItemHovered()) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const int c = static_cast<int>((m.x - origin.x) / cell), r = static_cast<int>((m.y - origin.y) / cell);
        const size_t i = static_cast<size_t>(r) * 16 + static_cast<size_t>(c);
        if (c >= 0 && c < 16 && i < palette_.size()) {
            const bool ours = i >= bank.palette_base && i < bank.palette_base + bank.colours * per;
            if (ours)
                ImGui::SetTooltip("pen %zu: #%06X\n%s colour %zu, pen %zu", i, palette_[i] & 0xffffff, bank.name.c_str(),
                                  (i - bank.palette_base) / per, (i - bank.palette_base) % per);
            else
                ImGui::SetTooltip("pen %zu: #%06X", i, palette_[i] & 0xffffff);
            if (ours && ImGui::IsItemClicked()) {
                colour_ = static_cast<u32>((i - bank.palette_base) / per);
                if (block_.bank == bank_) block_.colour = colour_;
            }
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// A tilemap in video RAM, drawn whole. Pick a cell's tile to edit it, or
// paint the open tile into cells: video RAM, which the game redraws, and on
// boards that know their scenes the scene's map in the program ROM too.
// Where the cells on screen came from: the last source_seconds_ before the
// frame on screen run again, traced, on a copy of the game (as trace_scene()).
void App::trace_tile_sources() {
    if (tile_job_ || catching_up()) return;
    auto job = std::make_unique<TileJob>();
    job->to = timeline_.current();
    job->from = std::max(0, job->to - source_seconds_ * 60);
    if (job->from >= job->to) return;
    job->thread = std::thread([j = job.get(), set = doc_.loaded_set(), start = doc_.inspect().start_scene(),
                               rec = recording_ ? std::optional<std::pair<int, int>>({recording_->scene, recording_->difficulty})
                                                : std::nullopt,
                               copy = timeline_.copy(job->from)]() mutable {
        std::string error;
        if (std::unique_ptr<Game> game = create_game(set, error)) {
            if (Inspect *ins = game->inspect()) {
                ins->set_start_scene(start);
                if (rec) ins->record_demo(rec->first, rec->second);
            }
            Timeline t(*game, std::move(copy));
            t.set_pictures(false);
            j->sources = trace_tiles(*game, t, j->from, j->to, &j->stop, &j->ran, false);
        }
        j->done = true;
    });
    tile_job_ = std::move(job);
}

void App::take_tile_sources() {
    if (!tile_job_ || !tile_job_->done) return;
    tile_job_->thread.join();
    if (!tile_job_->stop) tile_sources_ = std::move(tile_job_->sources);
    tile_job_.reset();
}

void App::tilemap_window() {
    ImGui::SetNextWindowPos(ImVec2(556 * scale_, 338 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(420 * scale_, 244 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Tilemaps", &show_tilemap_)) {
        ImGui::End();
        return;
    }
    const std::vector<TileLayer> layers = doc_.inspect().tile_layers();
    if (layers.empty()) {
        ImGui::TextDisabled("This board has no tilemaps.");
        ImGui::End();
        return;
    }
    layer_ = std::clamp(layer_, 0, static_cast<int>(layers.size()) - 1);
    if (ImGui::BeginCombo("Layer", layers[static_cast<size_t>(layer_)].name.c_str())) {
        for (size_t i = 0; i < layers.size(); ++i)
            if (ImGui::Selectable(layers[i].name.c_str(), static_cast<int>(i) == layer_)) layer_ = static_cast<int>(i);
        ImGui::EndCombo();
    }
    const TileLayer &layer = layers[static_cast<size_t>(layer_)];
    const GfxBank &bank = doc_.banks()[static_cast<size_t>(layer.bank)];
    const int tw = bank.layout.width, th = bank.layout.height;
    ImGui::SetNextItemWidth(100 * scale_);
    ImGui::SliderInt("Zoom", &map_zoom_, 1, 4);
    ImGui::SameLine();
    ImGui::Checkbox("Grid", &map_grid_);
    ImGui::SameLine();
    ImGui::RadioButton("Pick", &map_mode_, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Paint", &map_mode_, 1);
    const bool can_paint = !block_.tiles.empty() && block_.bank == layer.bank;
    // The scene on screen and its map of this layer in the program ROM:
    // painted cells go there too, so the scene has them each time it comes
    // and the edited ROMs (patch, Export ROMs) carry them to the PCB.
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    int owner = -1, last = -1;
    const SceneMap *rom_map = scene_map(scenes, doc_.inspect().game_state().scene, layer_, &owner, &last);
    if (map_mode_ == 1) {
        ImGui::SameLine();
        if (can_paint) ImGui::TextDisabled("tile %05X, colour %u", block_.tiles.front(), block_.colour);
        else ImGui::TextDisabled("open a tile of %s first", bank.name.c_str());
    }
    if (!scenes.empty()) {
        ImGui::Checkbox("Paint into the scene's map", &map_rom_);
        item_tooltip("Cells painted in the framed part go into the map the game copies to video RAM\n"
                              "when the scene begins, so the scene keeps them. The edit fits the PCB's EPROMs:\n"
                              "the patch and Export ROMs carry it.\n"
                              "Off, or outside the frame, paint only changes video RAM until the game redraws it.");
        ImGui::SameLine();
        if (!rom_map) {
            ImGui::TextDisabled("no scene map on screen: video RAM only");
        } else {
            std::string of = scenes[static_cast<size_t>(owner)].name;
            if (last > owner) of += " (kept to " + scenes[static_cast<size_t>(last)].name + ")";
            ImGui::TextDisabled("map of %s, %dx%d at %05x in the program ROM", of.c_str(), rom_map->w, rom_map->h, rom_map->address);
        }
    }
    const bool into_rom = map_mode_ == 1 && map_rom_ && rom_map;

    // Where each cell came from: the last seconds run again, traced.
    const bool board_traces = doc_.inspect().cell_address(layer_, 0, 0) != 0;
    TileSources::Layer *sources = nullptr;
    if (layer_ < static_cast<int>(tile_sources_.layers.size()) &&
        tile_sources_.layers[static_cast<size_t>(layer_)].cols == layer.cols &&
        tile_sources_.layers[static_cast<size_t>(layer_)].rows == layer.rows)
        sources = &tile_sources_.layers[static_cast<size_t>(layer_)];
    const std::span<const u8> rom = doc_.region("maincpu");
    // A cell's source, if painting there changes it: a word read from the
    // ROM, the ROM still as it was then.
    auto paintable = [&](const TileSource *s) {
        return s && s->frame >= 0 && s->write.found && s->write.size == 2 && s->write.rom + 1 < rom.size() &&
               static_cast<u32>(rom[s->write.rom] << 8 | rom[s->write.rom + 1]) == s->write.value;
    };
    if (board_traces) {
        if (tile_job_) {
            const int n = tile_job_->to - tile_job_->from;
            char text[48];
            std::snprintf(text, sizeof text, "tracing %d of %d frames", tile_job_->ran.load(), n);
            ImGui::ProgressBar(n ? static_cast<float>(tile_job_->ran.load()) / static_cast<float>(n) : 0.0f,
                               ImVec2(200 * scale_, 0), text);
            ImGui::SameLine();
            if (ImGui::Button("Stop")) tile_job_->stop = true;
        } else {
            ImGui::BeginDisabled(catching_up() || timeline_.current() == 0);
            if (ImGui::Button("Trace sources")) trace_tile_sources();
            ImGui::EndDisabled();
            item_tooltip("Runs the seconds before the frame on screen again, interpreted, and keeps each cell's\n"
                                  "last write and where in the program ROM its word was read from just before:\n"
                                  "the map, the table of blocks or the instruction that put it there.\n"
                                  "Then, in Paint, a cell can be painted into that ROM, so the game draws it each time.");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90 * scale_);
            ImGui::SliderInt("s back", &source_seconds_, 1, 120);
        }
        if (!tile_sources_.layers.empty()) {
            ImGui::SameLine();
            ImGui::Checkbox("Show sources", &map_sources_);
            ImGui::SameLine();
            ImGui::TextDisabled("frames %d-%d%s", tile_sources_.from, tile_sources_.to,
                                tile_sources_.to != timeline_.current() ? " (not the frame on screen)" : "");
            if (map_sources_) {
                ImGui::TextColored(ImVec4(0.3f, 0.9f, 0.3f, 1), "read from the ROM");
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.35f, 0.6f, 1.0f, 1), "an instruction's operand");
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1), "worked out");
                ImGui::SameLine();
                ImGui::TextDisabled("none: not written in those frames");
            }
            if (map_mode_ == 1) {
                ImGui::Checkbox("Paint into the ROM a cell came from", &map_source_rom_);
                item_tooltip("A cell whose word was read from the program ROM is painted there too, and the game\n"
                                      "runs again from where it wrote it: each cell that took the same word changes with it.\n"
                                      "The edit fits the PCB's EPROMs: the patch and Export ROMs carry it.");
            }
        }
    }

    const int pw = layer.cols * tw, ph = layer.rows * th;
    map_px_.assign(static_cast<size_t>(pw) * ph, kBackdrop);
    for (int r = 0; r < layer.rows; ++r)
        for (int c = 0; c < layer.cols; ++c) {
            const Cell cell = doc_.inspect().cell(layer_, c, r);
            tile_pixels(layer.bank, cell.code, cell.colour % std::max(1u, bank.colours),
                        &map_px_[static_cast<size_t>(r * th) * pw + c * tw], pw, true);
        }
    map_tex_.update(renderer_, pw, ph, map_px_.data());

    ImGui::BeginChild("map", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    const float z = static_cast<float>(map_zoom_);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("cells", ImVec2(pw * z, ph * z));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    add_pixels(dl, map_tex_.id(), origin, ImVec2(origin.x + pw * z, origin.y + ph * z));
    if (map_rom_ && rom_map) {  // the part of the layer the scene's map covers
        const ImVec2 b(origin.x + rom_map->w * tw * z, origin.y + rom_map->h * th * z);
        dl->AddRect(origin, b, IM_COL32(0, 0, 0, 200), 0.0f, 0, 3.0f);
        dl->AddRect(origin, b, IM_COL32(255, 255, 255, 230));
    }
    if (sources && map_sources_)
        for (int r = 0; r < layer.rows; ++r)
            for (int c = 0; c < layer.cols; ++c) {
                const TileSource &s = sources->cells[static_cast<size_t>(r * layer.cols + c)];
                if (s.frame < 0) continue;
                // A mark in the cell's corner: the tiles stay as they are.
                const ImU32 col = !s.write.found ? IM_COL32(255, 70, 60, 230)
                                  : s.write.immediate ? IM_COL32(80, 140, 255, 230)
                                                      : IM_COL32(70, 230, 70, 230);
                const float m = std::max(3.0f, std::min(tw, th) * z / 4);
                const ImVec2 a(origin.x + c * tw * z, origin.y + r * th * z);
                dl->AddRectFilled(a, ImVec2(a.x + m, a.y + m), col);
            }
    if (map_grid_) {
        for (int c = 1; c < layer.cols; ++c)
            dl->AddLine(ImVec2(origin.x + c * tw * z, origin.y), ImVec2(origin.x + c * tw * z, origin.y + ph * z),
                        IM_COL32(255, 255, 255, 40));
        for (int r = 1; r < layer.rows; ++r)
            dl->AddLine(ImVec2(origin.x, origin.y + r * th * z), ImVec2(origin.x + pw * z, origin.y + r * th * z),
                        IM_COL32(255, 255, 255, 40));
    }
    if (ImGui::IsItemHovered()) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const int c = static_cast<int>((m.x - origin.x) / (tw * z)), r = static_cast<int>((m.y - origin.y) / (th * z));
        if (c >= 0 && r >= 0 && c < layer.cols && r < layer.rows) {
            const Cell cell = doc_.inspect().cell(layer_, c, r);
            const TileSource *src = sources ? &sources->cells[static_cast<size_t>(r * layer.cols + c)] : nullptr;
            auto hex = [](u32 v, const char *f) {
                char b[16];
                std::snprintf(b, sizeof b, f, v);
                return std::string(b);
            };
            std::string tip = "cell " + std::to_string(c) + "," + std::to_string(r) + ": tile " + hex(cell.code, "%05X") +
                              ", colour " + std::to_string(cell.colour);
            if (src && src->frame < 0) {
                tip += "\nnot written in frames " + std::to_string(tile_sources_.from) + "-" + std::to_string(tile_sources_.to);
            } else if (src) {
                const TracedWrite &w = src->write;
                tip += "\nwritten at frame " + std::to_string(src->frame) + ": ";
                if (!w.found)
                    tip += "worked out, not read from the ROM just before";
                else
                    tip += std::string(w.immediate ? "an instruction's operand" : w.size == 2 ? "a word" : "a byte") + " at " +
                           hex(w.rom, "%06x") + " in the program ROM";
                if (const int n = w.found ? tile_sources_.sharing(w.rom) : 0; n > 1)
                    tip += " (" + std::to_string(n) + " cells took it)";
                if (w.size == 2 && w.value != doc_.inspect().map_word(layer_, cell)) tip += "\nthe cell changed since";
                else if (w.found && w.size == 2 && !paintable(src)) tip += "\nthe ROM there changed since";
                // The other cells that took the same word.
                if (w.found && map_sources_)
                    for (int r2 = 0; r2 < layer.rows; ++r2)
                        for (int c2 = 0; c2 < layer.cols; ++c2) {
                            const TileSource &o = sources->cells[static_cast<size_t>(r2 * layer.cols + c2)];
                            if (o.frame < 0 || !o.write.found || o.write.rom != w.rom || (c2 == c && r2 == r)) continue;
                            const ImVec2 a(origin.x + c2 * tw * z, origin.y + r2 * th * z);
                            dl->AddRect(a, ImVec2(a.x + tw * z, a.y + th * z), IM_COL32(255, 255, 255, 200));
                        }
            }
            ImGui::SetTooltip("%s", tip.c_str());
            const ImVec2 a(origin.x + c * tw * z, origin.y + r * th * z);
            dl->AddRect(a, ImVec2(a.x + tw * z, a.y + th * z), IM_COL32(255, 220, 0, 255));
            if (map_mode_ == 0 && ImGui::IsItemClicked())
                select_tile(layer.bank, cell.code, cell.colour % std::max(1u, bank.colours));
            else if (map_mode_ == 1 && can_paint && ImGui::IsItemActive()) {
                const Cell to{block_.tiles.front(), block_.colour % layer.colours};
                doc_.inspect().set_cell(layer_, c, r, to);
                if (into_rom && c < rom_map->w && r < rom_map->h) {
                    // One undo step a stroke.
                    if (!map_stroke_) doc_.begin_edit();
                    map_stroke_ = true;
                    const u16 w = doc_.inspect().map_word(layer_, to);
                    const u8 bytes[2] = {static_cast<u8>(w >> 8), static_cast<u8>(w)};
                    doc_.write_bytes("maincpu", rom_map->address + static_cast<u32>(r * rom_map->w + c) * 2, bytes);
                    // The game runs again from where it first shows the map.
                    if (doc_.take_bytes_changed()) rom_changed(first_frame_of(owner, last));
                } else if (map_source_rom_ && sources && paintable(src) && doc_.inspect().map_word(layer_, to) != src->write.value) {
                    if (!map_stroke_) doc_.begin_edit();
                    map_stroke_ = true;
                    const u32 at = src->write.rom;
                    const u16 w = doc_.inspect().map_word(layer_, to);
                    const u8 bytes[2] = {static_cast<u8>(w >> 8), static_cast<u8>(w)};
                    doc_.write_bytes("maincpu", at, bytes);
                    // Each cell that took the word takes the new one, from
                    // the first frame that wrote it on.
                    int first = src->frame;
                    for (TileSources::Layer &l : tile_sources_.layers)
                        for (TileSource &o : l.cells)
                            if (o.frame >= 0 && o.write.found && o.write.size == 2 && o.write.rom == at) {
                                o.write.value = w;
                                first = std::min(first, o.frame);
                            }
                    if (doc_.take_bytes_changed()) rom_changed(first);
                }
            }
        }
    }
    if (map_stroke_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        doc_.end_edit();
        map_stroke_ = false;
    }
    ImGui::EndChild();
    ImGui::End();
}

void App::sprites_window() {
    ImGui::SetNextWindowPos(ImVec2(984 * scale_, 590 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(300 * scale_, 300 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Sprites", &show_sprites_)) {
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("%zu on screen; click one to edit its tiles, Ctrl+click to group several", sprites_.size());
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Group: %zu", sprite_group_.size());
    ImGui::SameLine();
    ImGui::BeginDisabled(sprite_group_.empty());
    if (ImGui::Button("Add touching")) {
        auto touch = [&](const SpriteInfo &a, const SpriteInfo &b) {
            const int aw = a.w * doc_.tile_w(a.bank), ah = a.h * doc_.tile_h(a.bank);
            const int bw = b.w * doc_.tile_w(b.bank), bh = b.h * doc_.tile_h(b.bank);
            return a.x <= b.x + bw && b.x <= a.x + aw && a.y <= b.y + bh && b.y <= a.y + ah;
        };
        for (bool grew = true; grew;) {
            grew = false;
            for (const SpriteInfo &s : sprites_)
                if (!in_group(s.index) && std::any_of(sprite_group_.begin(), sprite_group_.end(),
                                                      [&](const SpriteInfo &g) { return touch(g, s); })) {
                    sprite_group_.push_back(s);
                    grew = true;
                }
        }
        std::sort(sprite_group_.begin(), sprite_group_.end(),
                  [](const SpriteInfo &a, const SpriteInfo &b) { return a.index < b.index; });
    }
    item_tooltip("Adds the sprites on screen that touch the group's, and those touching them: "
                          "a character made of several sprites");
    ImGui::SameLine();
    if (ImGui::Button("Clear")) sprite_group_.clear();
    ImGui::EndDisabled();
    ImGui::SameLine();
    {
        char name[64];
        std::snprintf(name, sizeof name, "%s-sprites-%05x", session_.set.def->name,
                      sprite_group_.empty() || sprite_group_.front().tiles.empty() ? 0 : sprite_group_.front().tiles.front());
        sprites_png_buttons(sprite_group_, name);
    }
    // Up and Down: the sprite before or after, opened in the editor.
    {
        int row = -1;
        for (size_t r = 0; r < sprites_.size(); ++r)
            if (sprites_[r].index == hot_sprite_) row = static_cast<int>(r);
        if (const int to = list_key(row, static_cast<int>(sprites_.size())); to >= 0) {
            pick_sprite(sprites_[static_cast<size_t>(to)], false);
            scroll_to_sprite_ = true;
        }
    }
    // The enemy each sprite is part of (on boards that know their enemies).
    std::map<int, LivePicture> enemy_of;
    const std::vector<SlotTable> slot_tables = doc_.inspect().slot_tables();
    if (!catching_up())
        for (const LivePicture &e : doc_.inspect().enemy_pictures())
            for (const SpriteInfo &s : screen_sprites_of(e)) enemy_of.emplace(s.index, e);
    const bool enemies = !doc_.inspect().scenes().empty();
    if (ImGui::BeginTable("list", enemies ? 6 : 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("X,Y");
        ImGui::TableSetupColumn("Size");
        ImGui::TableSetupColumn("Tile");
        ImGui::TableSetupColumn("Colour");
        if (enemies) ImGui::TableSetupColumn("Enemy");
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(sprites_.size()));
        // The row picked by a key is drawn, so it can be scrolled to.
        if (scroll_to_sprite_)
            for (size_t r = 0; r < sprites_.size(); ++r)
                if (sprites_[r].index == hot_sprite_) clip.IncludeItemByIndex(static_cast<int>(r));
        while (clip.Step()) {
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                const SpriteInfo &s = sprites_[static_cast<size_t>(i)];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                char label[16];
                std::snprintf(label, sizeof label, "%d", s.index);
                if (ImGui::Selectable(label, s.index == hot_sprite_ || in_group(s.index), ImGuiSelectableFlags_SpanAllColumns))
                    pick_sprite(s, ImGui::GetIO().KeyCtrl);
                if (scroll_to_sprite_ && s.index == hot_sprite_) {
                    ImGui::SetScrollHereY(0.5f);
                    scroll_to_sprite_ = false;
                }
                ImGui::TableNextColumn();
                ImGui::Text("%d,%d", s.x, s.y);
                ImGui::TableNextColumn();
                ImGui::Text("%dx%d%s%s", s.w, s.h, s.flip_x ? " fx" : "", s.flip_y ? " fy" : "");
                ImGui::TableNextColumn();
                ImGui::Text("%05X", s.tiles.empty() ? 0 : s.tiles.front());
                ImGui::TableNextColumn();
                ImGui::Text("%u", s.colour);
                if (enemies) {
                    ImGui::TableNextColumn();
                    if (const auto e = enemy_of.find(s.index); e != enemy_of.end()) {
                        ImGui::Text("%02x", e->second.type);
                        if (ImGui::IsItemHovered()) {
                            const SlotTable *t = slot_tables.empty() ? nullptr : &slot_tables[0];
                            const int slot = t && t->stride ? static_cast<int>((e->second.slot - t->base) / t->stride) : -1;
                            const u32 step = timeline_.spawn_step(e->second.slot, timeline_.current() - 1);
                            if (step) ImGui::SetTooltip("Part of enemy %02x, in slot %d, sent in by the step at %05x", e->second.type, slot, step);
                            else ImGui::SetTooltip("Part of enemy %02x, in slot %d (not sent in by a step of the script)", e->second.type, slot);
                        }
                    }
                }
            }
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------

// The game since reset, frame by frame: the phases the controls put it in
// (the attract mode with its demo, a credit, playing), a picture at each
// keyframe (where a control changes), and a lane of presses for each
// control. Clicking the ruler or a picture goes there; clicking a lane adds
// a press, dragging one moves it (by its right end: longer or shorter), and
// right-clicking takes it away. The game runs again from the change.
void App::timeline_window() {
    ImGui::SetNextWindowPos(ImVec2(8 * scale_, 590 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(968 * scale_, 300 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Timeline", &show_timeline_)) {
        ImGui::End();
        return;
    }
    Timeline &t = timeline_;
    const double hz = doc_.game().video().refresh_hz;
    const std::vector<int> keys = t.keyframes();
    // The main keyframes: where a section of the game begins (a scene, the
    // title...), or where the controls change on boards that can't tell.
    const std::vector<Section> sections = t.sections();
    std::vector<int> main_keys;
    for (const Section &sec : sections) main_keys.push_back(sec.start);
    if (sections.empty()) main_keys = keys;
    // The frame on screen (or that will be, once the game runs to it).
    const int shown = (catching_up() ? catch_up_ : t.current()) - 1;
    auto go = [&](int f) {
        paused_ = true;
        go_to(f);
        tl_show_now_ = !tl_scrub_;
    };
    auto prev_key = [&] {
        int k = 0;
        for (int key : main_keys)
            if (key < shown) k = key;
        return k;
    };
    auto next_key = [&] {
        for (int key : main_keys)
            if (key > shown) return key;
        return t.length() - 1;
    };

    // Going along it.
    const bool window_keys = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;
    ImGui::BeginDisabled(t.current() == 0);
    if (ImGui::Button("|<") || (window_keys && ImGui::IsKeyPressed(ImGuiKey_Home))) go(0);
    item_tooltip("the start (reset)  [Home]");
    ImGui::SameLine();
    if (ImGui::Button("<<") || (window_keys && ImGui::IsKeyPressed(ImGuiKey_PageUp))) go(prev_key() + 1);
    item_tooltip("the keyframe before  [Page Up]");
    ImGui::SameLine();
    if (ImGui::Button("<") || (window_keys && ImGui::IsKeyPressed(ImGuiKey_Comma))) go(t.current() - 1);
    item_tooltip("a frame back  [,]");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(paused_ ? "Play" : "Pause")) paused_ = !paused_;
    ImGui::SameLine();
    if (ImGui::Button(">") || (window_keys && ImGui::IsKeyPressed(ImGuiKey_Period))) {
        paused_ = true;
        step_ = true;
    }
    item_tooltip("a frame on  [.]");
    ImGui::SameLine();
    ImGui::BeginDisabled(t.current() >= t.length());
    if (ImGui::Button(">>") || (window_keys && ImGui::IsKeyPressed(ImGuiKey_PageDown))) go(next_key() + 1);
    item_tooltip("the keyframe after  [Page Down]");
    ImGui::SameLine();
    if (ImGui::Button(">|") || (window_keys && ImGui::IsKeyPressed(ImGuiKey_End))) go(t.length());
    item_tooltip("the end, where what you play is recorded  [End]");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Text("frame %d of %d  %s", std::max(shown, 0), t.length(), frame_time(std::max(shown, 0), hz).c_str());
    item_tooltip("Going to a frame loads the save state the timeline keeps\nevery %d frames before it (%zu now, %zu KiB) and runs on from there.",
                          Timeline::kInterval, t.snapshot_count(), t.snapshot_bytes() / 1024);
    ImGui::SameLine();
    if (t.current() < t.length()) ImGui::TextDisabled("playing the timeline back");
    else ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), paused_ ? "at the end: what is played is recorded" : "recording");

    // It throws inputs away (no undo for the timeline yet): ask first.
    if (ImGui::Button("Record from here")) {
        if (t.current() < t.length()) ImGui::OpenPopup("Record from here?");
        else t.cut(t.current());
    }
    item_tooltip("Throws the inputs after this frame away: what you play from here is recorded");
    if (ImGui::BeginPopupModal("Record from here?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("The inputs of frames %d to %d go, and can't come back (save the timeline first to keep them).",
                    t.current(), t.length() - 1);
        if (ImGui::Button("Throw them away")) {
            t.cut(t.current());
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Save..."))
        ask_path(PathAction::SaveTimeline, "Save the timeline's inputs (.tadtimeline)", timeline_path_);
    ImGui::SameLine();
    if (ImGui::Button("Load...")) ask_path(PathAction::LoadTimeline, "Load a timeline (.tadtimeline)", timeline_path_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110 * scale_);
    ImGui::SliderFloat("Zoom", &tl_zoom_, 0.1f, 16.0f, "%.1f px", ImGuiSliderFlags_Logarithmic);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90 * scale_);
    ImGui::SliderInt("New press", &tl_new_length_, 1, 60, "%d frames");
    ImGui::SameLine();
    // Four or six players (Blood Bros.'s native mode): theirs too.
    if (tl_players_rev_ != doc_.revision()) {
        tl_players_rev_ = doc_.revision();
        tl_players_ = doc_.inspect().players().value_or(2);
    }
    const int players = tl_players_;
    const std::string others = players > 2 ? "Players 2-" + std::to_string(players) : "Player 2";
    ImGui::Checkbox(others.c_str(), &tl_p2_);

    // The lanes shown: player 1's, the others' when asked for or used.
    std::vector<int> lanes;
    std::vector<std::vector<Press>> presses;
    for (size_t i = 0; i < kLanes.size(); ++i) {
        std::vector<Press> p = t.presses(static_cast<int>(i));
        if (kLanes[i].player >= 1 && !(tl_p2_ && kLanes[i].player < players) && p.empty()) continue;
        lanes.push_back(static_cast<int>(i));
        presses.push_back(std::move(p));
    }
    // Under them, the enemies: a row of how many were in, and when it's
    // open, a row for each in view, from the frame it came in to the frame
    // it went.
    const std::vector<SlotTable> enemy_tables = doc_.inspect().slot_tables();
    const std::vector<EnemyLife> lives = enemy_tables.empty() ? std::vector<EnemyLife>{} : t.enemy_lives();
    const int ran = t.ran_to();
    auto life_end = [&](const EnemyLife &l) { return l.last >= 0 ? l.last : ran; };
    auto lane_key = [](const EnemyLife &l) { return l.step ? l.step : 0xff000000u | static_cast<u32>(l.type); };
    // What each enemy fired and left, where the trace of a scene saw it
    // (SlotLife::parent): by its slot and the frame it came in, the frames
    // and the tables.
    std::map<std::pair<int, int>, std::vector<std::pair<int, int>>> left_of;
    if (!traced_.tracing)
        for (const SlotLife &c : traced_.lives)
            if (c.parent >= 0 && c.parent < static_cast<int>(traced_.lives.size())) {
                const SlotLife &p = traced_.lives[static_cast<size_t>(c.parent)];
                if (p.table == 0 && c.table != 0) left_of[{p.slot, p.first}].push_back({c.first, c.table});
            }
    auto left_by_life = [&](const EnemyLife &l) -> const std::vector<std::pair<int, int>> * {
        for (int d = -1; d <= 1; ++d)
            if (const auto it = left_of.find({l.slot, l.first + d}); it != left_of.end()) return &it->second;
        return nullptr;
    };

    const float s = scale_;
    const float label_w = 64 * s, ruler_h = 18 * s, phase_h = 16 * s, thumb_h = Timeline::kThumbH * s,
                thumb_w = Timeline::kThumbW * s, lane_h = 15 * s;
    const float px = tl_zoom_ * s;
    const int frames = t.length() + static_cast<int>(hz * 20);  // and room to record into
    const float content_w = label_w + frames * px;
    const float y_off_lanes = ruler_h + phase_h + thumb_h + 6 * s;

    // (Home, End and the page keys go to a frame, above: they don't scroll it.)
    ImGui::BeginChild("lanes", ImVec2(0, 0), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoNavInputs);
    std::vector<const EnemyLife *> rows_of;  // the enemies in view, as they came in
    if (!enemy_tables.empty() && tl_enemies_open_) {
        const float sx = ImGui::GetScrollX();
        const int v0 = static_cast<int>(std::floor(sx / px)),
                  v1 = static_cast<int>((sx + ImGui::GetContentRegionAvail().x - label_w) / px) + 1;
        for (const EnemyLife &l : lives)
            if (life_end(l) > v0 && l.first <= v1 && !tl_hidden_.count(lane_key(l))) rows_of.push_back(&l);
    }
    const size_t enemy_rows = enemy_tables.empty() ? 0 : 1 + rows_of.size();
    const float content_h = y_off_lanes + (lanes.size() + enemy_rows) * lane_h + 4 * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("canvas", ImVec2(content_w, content_h),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 clip_min = dl->GetClipRectMin(), clip_max = dl->GetClipRectMax();
    const float left = clip_min.x + label_w;  // frames show right of the labels
    auto fx = [&](int f) { return o.x + label_w + static_cast<float>(f) * px; };
    auto frame_at = [&](float x) { return static_cast<int>(std::floor((x - o.x - label_w) / px)); };
    const int first = std::max(0, frame_at(left)), last = std::min(frames, frame_at(clip_max.x) + 1);
    const float y_phase = o.y + ruler_h, y_thumb = y_phase + phase_h, y_lanes = o.y + y_off_lanes;
    const float bottom = o.y + content_h;
    tl_lane0_ = ImVec2(fx(0), y_lanes);
    tl_px_ = px;
    tl_lane_h_ = lane_h;
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);

    // Ruler: a frame number every 56 pixels or more.
    static const int kSteps[] = {1, 2, 5, 10, 20, 30, 60, 120, 300, 600, 1200, 3000, 6000, 12000, 30000, 60000};
    int step = kSteps[std::size(kSteps) - 1];
    for (int st : kSteps)
        if (st * px >= 56 * s) {
            step = st;
            break;
        }
    for (int f = first / step * step; f <= last; f += step) {
        const float x = fx(f);
        dl->AddLine(ImVec2(x, o.y + ruler_h * 0.45f), ImVec2(x, o.y + ruler_h), dim);
        dl->AddText(ImVec2(x + 3 * s, o.y), dim, std::to_string(f).c_str());
    }
    if (px >= 3 * s)
        for (int f = first; f <= last; ++f) {
            const float x = fx(f);
            dl->AddLine(ImVec2(x, o.y + ruler_h * 0.8f), ImVec2(x, o.y + ruler_h), dim);
        }

    // The game's sections, as the board tells them (with the enemies left
    // in a scene drawn along its bottom), or the phases the controls give.
    const Phases ph = t.phases();
    // The spawn steps of every scene, by the step after them: where the
    // script waits once it has sent an enemy in.
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    std::unordered_map<u32, const SpawnStep *> spawn_at;
    for (const SceneInfo &sc : scenes)
        for (const SpawnStep &st : sc.steps)
            if (st.kind == SpawnStep::Kind::Spawn) spawn_at[st.at + 6] = &st;
    const int end = t.length();
    auto band = [&](int a, int b, ImU32 colour, const char *name) {
        if (a < 0 || b <= a) return;
        const float x0 = std::max(fx(a), left), x1 = std::min(fx(b), clip_max.x);
        if (x1 <= x0) return;
        dl->AddRectFilled(ImVec2(x0, y_phase + 1), ImVec2(x1, y_phase + phase_h - 1), colour, 2 * s);
        dl->PushClipRect(ImVec2(x0, y_phase), ImVec2(x1, y_phase + phase_h), true);
        dl->AddText(ImVec2(x0 + 4 * s, y_phase + 1 * s), IM_COL32(255, 255, 255, 230), name);
        dl->PopClipRect();
    };
    auto section_colour = [](const std::string &n) {
        if (n.starts_with("demo")) return IM_COL32(110, 70, 150, 255);
        if (n == "ending") return IM_COL32(170, 130, 30, 255);
        if (!n.empty() && n[0] >= '1' && n[0] <= '9')  // a scene: a colour a stage
            return (n[0] - '0') % 2 ? IM_COL32(40, 125, 65, 255) : IM_COL32(30, 105, 120, 255);
        return IM_COL32(70, 80, 110, 255);
    };
    if (!sections.empty()) {
        for (const Section &sec : sections) {
            band(sec.start, sec.end, section_colour(sec.name), sec.name.c_str());
            const float x0 = std::max(fx(sec.start), left), x1 = std::min(fx(sec.end), clip_max.x);
            for (float x = x0; x < x1; x += 2 * s) {
                const FrameState *st = t.state_at(frame_at(x));
                if (!st || st->enemies == 0xff || st->enemies == 0) continue;
                // A strip under the name, as tall as the share of enemies left.
                const float h = 3 * s * st->enemies_left / st->enemies;
                dl->AddRectFilled(ImVec2(x, y_phase + phase_h - 1 * s - h), ImVec2(x + 2 * s, y_phase + phase_h - 1 * s),
                                  IM_COL32(255, 110, 90, 200));
            }
        }
        // A tick where an enemy came in: the script went on from a spawn.
        const int f0 = std::max(frame_at(left), 1), f1 = std::min(frame_at(clip_max.x) + 1, t.length());
        for (int f = f0; f < f1; ++f) {
            const FrameState *st = t.state_at(f), *before = t.state_at(f - 1);
            if (!st || !before || st->script == before->script || !spawn_at.count(st->script)) continue;
            const float x = fx(f);
            dl->AddRectFilled(ImVec2(x - 1 * s, y_phase + 1), ImVec2(x + 2 * s, y_phase + phase_h - 1),
                              spawn_at[st->script]->at == hot_step_ ? IM_COL32(255, 255, 255, 255)
                                                                    : IM_COL32(255, 160, 230, 220));
        }
        // What the game did after an edit, as it did it before: hatched,
        // until those frames run again.
        if (const int old = t.old_from(); old < end) {
            const float x0 = std::max(fx(old), left), x1 = std::min(fx(end), clip_max.x);
            if (x0 < x1) {
                dl->AddRectFilled(ImVec2(x0, y_phase), ImVec2(x1, y_phase + phase_h), IM_COL32(20, 20, 24, 150));
                dl->PushClipRect(ImVec2(x0, y_phase), ImVec2(x1, y_phase + phase_h), true);
                for (float x = x0 - phase_h; x < x1; x += 6 * s)
                    dl->AddLine(ImVec2(x, y_phase + phase_h), ImVec2(x + phase_h, y_phase), IM_COL32(200, 200, 200, 90));
                dl->PopClipRect();
            }
        }
    } else {
        band(0, ph.credit >= 0 ? ph.credit : end, IM_COL32(70, 80, 150, 255), "attract mode, demo");
        if (ph.credit >= 0) band(ph.credit, ph.playing >= 0 ? ph.playing : end, IM_COL32(160, 115, 30, 255), "credit");
        if (ph.playing >= 0) band(ph.playing, end, IM_COL32(40, 125, 65, 255), "playing");
    }

    // Keyframes: a mark across the lanes, and its picture where there's room.
    struct Thumb {
        int frame;
        float x;
        const std::vector<u32> *px;
    };
    std::vector<Thumb> thumbs;
    float room = -1e9f;
    for (int k : main_keys) {
        const float x = fx(k);
        if (x < left - thumb_w || x > clip_max.x) continue;
        dl->AddLine(ImVec2(x, y_thumb), ImVec2(x, bottom), IM_COL32(255, 255, 255, sections.empty() ? 40 : 90));
        if (x >= room) {
            thumbs.push_back({k, x, sections.empty() ? t.thumbnail(k) : t.section_picture(k)});
            room = x + thumb_w + 3 * s;
        }
    }
    if (!sections.empty())  // where the controls change: across the lanes
        for (int k : keys) {
            const float x = fx(k);
            if (x >= left && x <= clip_max.x) dl->AddLine(ImVec2(x, y_lanes), ImVec2(x, bottom), IM_COL32(255, 255, 255, 30));
        }
    if (!thumbs.empty()) {
        constexpr int tw = Timeline::kThumbW, th = Timeline::kThumbH;
        const int n = static_cast<int>(thumbs.size());
        thumb_px_.assign(static_cast<size_t>(tw) * n * th, 0xff000000u);
        for (int i = 0; i < n; ++i)
            if (thumbs[static_cast<size_t>(i)].px)
                for (int y = 0; y < th; ++y)
                    std::memcpy(&thumb_px_[static_cast<size_t>(y) * tw * n + static_cast<size_t>(i) * tw],
                                thumbs[static_cast<size_t>(i)].px->data() + static_cast<size_t>(y) * tw, tw * 4);
        thumb_tex_.update(renderer_, tw * n, th, thumb_px_.data());
        const ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
        if (pio.DrawCallback_SetSamplerNearest) dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
        for (int i = 0; i < n; ++i) {
            const Thumb &th_ = thumbs[static_cast<size_t>(i)];
            const ImVec2 a(th_.x + 1, y_thumb + 2 * s), b(th_.x + 1 + thumb_w, y_thumb + 2 * s + thumb_h);
            if (th_.px) {
                dl->AddImage(thumb_tex_.id(), a, b, ImVec2(static_cast<float>(i) / n, 0),
                             ImVec2(static_cast<float>(i + 1) / n, 1));
            } else {  // not run through since it changed: going there draws it
                dl->AddRectFilled(a, b, IM_COL32(40, 40, 48, 255));
                dl->AddText(ImVec2(a.x + 4 * s, a.y + 4 * s), dim, "?");
            }
            dl->AddRect(a, b, th_.frame == shown ? IM_COL32(255, 220, 0, 255) : IM_COL32(255, 255, 255, 60));
        }
        if (pio.DrawCallback_SetSamplerLinear) dl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
    }

    // Lanes.
    const ImVec2 m = ImGui::GetIO().MousePos;
    const int drag_by = tl_drag_ ? static_cast<int>(std::lround((m.x - tl_drag_x_) / px)) : 0;
    for (size_t r = 0; r < lanes.size(); ++r) {
        const float y = y_lanes + static_cast<float>(r) * lane_h;
        if (r % 2) dl->AddRectFilled(ImVec2(left, y), ImVec2(clip_max.x, y + lane_h), IM_COL32(255, 255, 255, 8));
        const Lane &lane = kLanes[static_cast<size_t>(lanes[r])];
        const ImU32 colour = lane_colour(lane);
        for (Press p : presses[r]) {
            const bool dragged = tl_drag_ && p.lane == tl_press_.lane && p.start == tl_press_.start;
            if (dragged && tl_drag_ == 1) p.start = std::max(0, p.start + drag_by);
            if (dragged && tl_drag_ == 2) p.length = std::max(1, p.length + drag_by);
            if (p.end() < first || p.start > last) continue;
            const float x0 = fx(p.start), x1 = std::max(fx(p.end()), x0 + 2 * s);
            dl->AddRectFilled(ImVec2(x0, y + 2 * s), ImVec2(x1, y + lane_h - 2 * s), dragged ? (colour & 0x80ffffffu) : colour,
                              2 * s);
            if (dragged) dl->AddRect(ImVec2(x0, y + 2 * s), ImVec2(x1, y + lane_h - 2 * s), IM_COL32(255, 255, 255, 255), 2 * s);
        }
    }

    // The enemies.
    const float y_enemies = y_lanes + static_cast<float>(lanes.size()) * lane_h;
    auto type_colour = [](int type, int alpha) {
        float r, g, b;
        ImGui::ColorConvertHSVtoRGB(std::fmod(static_cast<float>(type) * 0.618034f, 1.0f), 0.55f, 0.9f, r, g, b);
        return IM_COL32(static_cast<int>(r * 255), static_cast<int>(g * 255), static_cast<int>(b * 255), alpha);
    };
    if (enemy_rows) {
        // How many were in, frame by frame.
        dl->AddRectFilled(ImVec2(left, y_enemies), ImVec2(clip_max.x, y_enemies + lane_h), IM_COL32(255, 90, 70, 16));
        const int a = first, b = std::max(a, std::min(last + 1, ran));
        std::vector<int> in(static_cast<size_t>(b - a + 1), 0);
        for (const EnemyLife &l : lives)
            if (const int f0 = std::max(l.first, a), f1 = std::min(life_end(l), b); f0 < f1) {
                ++in[static_cast<size_t>(f0 - a)];
                --in[static_cast<size_t>(f1 - a)];
            }
        // As tall as the most there were in at once.
        std::map<int, int> ins;
        for (const EnemyLife &l : lives) {
            ++ins[l.first];
            --ins[life_end(l)];
        }
        int most_in = 1;
        for (int n = 0; const auto &[f, d] : ins) most_in = std::max(most_in, n += d);
        const float most = static_cast<float>(most_in);
        for (int f = a, n = 0; f < b;) {
            n += in[static_cast<size_t>(f - a)];
            int g = f + 1;  // the frames with as many in
            while (g < b && in[static_cast<size_t>(g - a)] == 0) ++g;
            if (n > 0) {
                const float h = std::max((lane_h - 4 * s) * std::min(n / most, 1.0f), 1.0f);
                dl->AddRectFilled(ImVec2(fx(f), y_enemies + lane_h - 2 * s - h), ImVec2(fx(g), y_enemies + lane_h - 2 * s),
                                  IM_COL32(255, 110, 90, 200));
            }
            f = g;
        }
        for (size_t i = 0; i < rows_of.size(); ++i) {
            const EnemyLife &l = *rows_of[i];
            const float y = y_enemies + static_cast<float>(i + 1) * lane_h;
            if (y + lane_h < clip_min.y || y > clip_max.y) continue;
            if (i % 2) dl->AddRectFilled(ImVec2(left, y), ImVec2(clip_max.x, y + lane_h), IM_COL32(255, 255, 255, 8));
            const int e = life_end(l);
            if (e < first || l.first > last) continue;
            const float x0 = fx(l.first), x1 = std::max(fx(e), x0 + 2 * s);
            const ImVec2 p0(x0, y + 2 * s), p1(x1, y + lane_h - 2 * s);
            // Its progress: whole till it was shot down, dim after (as it
            // dies), a tick for each hit, a cross where it was shot down.
            const float xd = l.died >= 0 ? std::clamp(fx(l.died), x0, x1) : x1;
            dl->AddRectFilled(p0, ImVec2(xd, p1.y), type_colour(l.type, l.last >= 0 ? 230 : 140), 2 * s);
            if (xd < x1) dl->AddRectFilled(ImVec2(xd, p0.y), p1, type_colour(l.type, 70), 2 * s);
            for (const int h : l.hits)
                if (const float hx = fx(h); hx >= x0 && hx <= x1)
                    dl->AddLine(ImVec2(hx, p0.y), ImVec2(hx, p1.y), IM_COL32(255, 255, 255, 220), 1.5f * s);
            if (l.died >= 0) {
                const float c = (p1.y - p0.y) * 0.5f, cy = (p0.y + p1.y) * 0.5f;
                dl->AddLine(ImVec2(xd - c, cy - c), ImVec2(xd + c, cy + c), IM_COL32(255, 60, 50, 255), 2 * s);
                dl->AddLine(ImVec2(xd - c, cy + c), ImVec2(xd + c, cy - c), IM_COL32(255, 60, 50, 255), 2 * s);
            }
            // What it fired (a triangle) and left (a square), as the trace saw.
            if (const auto *left = left_by_life(l))
                for (const auto &[cf, table] : *left) {
                    const float cx = fx(cf), r = 2.5f * s;
                    if (table == 1)
                        dl->AddTriangleFilled(ImVec2(cx - r, p1.y - 2 * r), ImVec2(cx + r, p1.y - 2 * r), ImVec2(cx, p1.y),
                                              IM_COL32(255, 230, 80, 255));
                    else
                        dl->AddRectFilled(ImVec2(cx - r, p1.y - 2 * r), ImVec2(cx + r, p1.y), IM_COL32(120, 230, 255, 255));
                }
            if (l.step && l.step == hot_step_) dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 255), 2 * s, 0, 2 * s);
            char name[8];
            std::snprintf(name, sizeof name, "%02x", l.type);
            const float tx = std::max(x0, left) + 3 * s;
            if (tx + ImGui::CalcTextSize(name).x <= x1) {
                dl->PushClipRect(ImVec2(std::max(x0, left), y), ImVec2(std::min(x1, clip_max.x), y + lane_h), true);
                dl->AddText(ImVec2(tx, y), IM_COL32(20, 20, 24, 255), name);
                dl->PopClipRect();
            }
        }
    }

    // Now: the frames left of the line have run.
    const float now_x = fx(t.current());
    dl->AddLine(ImVec2(now_x, o.y), ImVec2(now_x, bottom), IM_COL32(255, 70, 60, 255), 2 * s);
    if (t.length() > 0) dl->AddLine(ImVec2(fx(end), y_phase), ImVec2(fx(end), bottom), IM_COL32(255, 255, 255, 90), 1);

    // Labels, over the frames scrolled under them.
    dl->AddRectFilled(clip_min, ImVec2(left, clip_max.y), IM_COL32(30, 30, 36, 255));
    dl->AddText(ImVec2(clip_min.x + 4 * s, o.y), dim, "frame");
    dl->AddText(ImVec2(clip_min.x + 4 * s, y_phase), dim, "phase");
    dl->AddText(ImVec2(clip_min.x + 4 * s, y_thumb + 2 * s), dim, "keys");
    for (size_t r = 0; r < lanes.size(); ++r)
        dl->AddText(ImVec2(clip_min.x + 4 * s, y_lanes + static_cast<float>(r) * lane_h), text,
                    kLanes[static_cast<size_t>(lanes[r])].name);
    if (enemy_rows) {
        // An arrow, pointing down when it's open.
        const float ax = clip_min.x + 4 * s, ay = y_enemies + lane_h * 0.5f, r = 3.5f * s;
        if (tl_enemies_open_)
            dl->AddTriangleFilled(ImVec2(ax, ay - r * 0.6f), ImVec2(ax + 2 * r, ay - r * 0.6f), ImVec2(ax + r, ay + r * 0.8f), text);
        else
            dl->AddTriangleFilled(ImVec2(ax + r * 0.4f, ay - r), ImVec2(ax + r * 0.4f, ay + r), ImVec2(ax + r * 2.0f, ay), text);
        dl->AddText(ImVec2(ax + 10 * s, y_enemies), text, "enemies");
        for (size_t i = 0; i < rows_of.size(); ++i) {
            const EnemyLife &l = *rows_of[i];
            const float y = y_enemies + static_cast<float>(i + 1) * lane_h;
            if (y + lane_h < clip_min.y || y > clip_max.y) continue;
            char name[24];
            std::snprintf(name, sizeof name, "%02x  #%d", l.type, l.slot);
            dl->AddRectFilled(ImVec2(clip_min.x + 8 * s, y + 4 * s), ImVec2(clip_min.x + 12 * s, y + lane_h - 4 * s),
                              type_colour(l.type, 255));
            dl->AddText(ImVec2(clip_min.x + 16 * s, y), l.step == hot_step_ && l.step ? text : dim, name);
        }
    }

    // Scrolled down (to the enemies' rows), the ruler stays at the top, over
    // what went under it: the rows keep their frame numbers, and a press on
    // it goes to the frame as on the ruler itself.
    const bool pinned = ImGui::GetScrollY() > 0;
    if (pinned) {
        const float y = clip_min.y;
        dl->AddRectFilled(ImVec2(clip_min.x, y), ImVec2(clip_max.x, y + ruler_h), IM_COL32(30, 30, 36, 255));
        dl->PushClipRect(ImVec2(left, y), ImVec2(clip_max.x, y + ruler_h), true);
        for (int f = first / step * step; f <= last; f += step) {
            const float x = fx(f);
            dl->AddLine(ImVec2(x, y + ruler_h * 0.45f), ImVec2(x, y + ruler_h), dim);
            dl->AddText(ImVec2(x + 3 * s, y), dim, std::to_string(f).c_str());
        }
        dl->AddLine(ImVec2(now_x, y), ImVec2(now_x, y + ruler_h), IM_COL32(255, 70, 60, 255), 2 * s);
        dl->PopClipRect();
        dl->AddText(ImVec2(clip_min.x + 4 * s, y), dim, "frame");
        dl->AddLine(ImVec2(clip_min.x, y + ruler_h), ImVec2(clip_max.x, y + ruler_h), IM_COL32(255, 255, 255, 50));
    }

    // The mouse.
    const int mf = frame_at(m.x);
    const bool on_pin = pinned && m.y < clip_min.y + ruler_h;
    const bool on_enemies = !on_pin && enemy_rows && m.y >= y_enemies && m.y < y_enemies + lane_h;
    if (hovered && on_enemies && m.x < left) {
        ImGui::SetTooltip("%zu enemies came in, as far as the game ran\nclick: %s%s", lives.size(),
                          tl_enemies_open_ ? "close" : "a row for each",
                          tl_hidden_.empty() ? "" : "\nright-click: show the rows hidden");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) tl_enemies_open_ = !tl_enemies_open_;
    }
    // Right-click an enemy's row: hide it (and the others its step sent),
    // or all but it; on the enemies row, show them all again.
    if (hovered && !on_pin && enemy_rows && m.y >= y_enemies && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !tl_drag_) {
        const size_t r = static_cast<size_t>((m.y - y_enemies) / lane_h);
        if (r == 0 && (!tl_hidden_.empty() || tl_only_)) {
            tl_menu_key_ = 0;
            ImGui::OpenPopup("enemy rows");
        } else if (r >= 1 && r - 1 < rows_of.size()) {
            tl_menu_key_ = lane_key(*rows_of[r - 1]);
            ImGui::OpenPopup("enemy rows");
        }
    }
    if (ImGui::BeginPopup("enemy rows")) {
        if (tl_menu_key_) {
            const bool by_step = !(tl_menu_key_ & 0xff000000u);
            char what[64];
            if (by_step) std::snprintf(what, sizeof what, "Hide the rows of step %05x", tl_menu_key_);
            else std::snprintf(what, sizeof what, "Hide the rows of type %02x (no step)", tl_menu_key_ & 0xff);
            if (ImGui::MenuItem(what)) {
                tl_hidden_.insert(tl_menu_key_);
                if (tl_only_ == tl_menu_key_) tl_only_ = 0;
            }
            item_tooltip("Their sprites go from the Game too.");
            if (ImGui::MenuItem("Hide all the others")) {
                for (const EnemyLife &l : lives)
                    if (lane_key(l) != tl_menu_key_) tl_hidden_.insert(lane_key(l));
                tl_hidden_.erase(tl_menu_key_);
                tl_only_ = tl_menu_key_;
            }
            item_tooltip("On the Game, no sprite but this one's (or its step's) either.");
        }
        char all[48];
        std::snprintf(all, sizeof all, "Show all (%zu hidden)", tl_hidden_.size());
        if (ImGui::MenuItem(all, nullptr, false, !tl_hidden_.empty() || tl_only_)) {
            tl_hidden_.clear();
            tl_only_ = 0;
        }
        ImGui::EndPopup();
    }
    if (hovered && on_pin) {
        if (m.x >= left && mf >= 0 && !tl_drag_) {
            ImGui::SetTooltip("frame %d (%s)", mf, frame_time(mf, hz).c_str());
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) tl_scrub_ = true;
        }
    } else if (hovered && m.x >= left && mf >= 0) {
        if (m.y < y_lanes) {
            // Ruler, phases, pictures: go there.
            std::string phase = ph.playing >= 0 && mf >= ph.playing ? "playing"
                                : ph.credit >= 0 && mf >= ph.credit ? "credit"
                                                                    : "attract mode";
            if (const FrameState *st = t.state_at(mf)) {
                phase = t.section_names()[st->section];
                if (st->enemies != 0xff)
                    phase += ", " + std::to_string(st->enemies_left) + " of " + std::to_string(st->enemies) + " enemies left";
                // An enemy that came in about here (within a few pixels: the nearest).
                const int reach = std::max(1, static_cast<int>(6 * s / px));
                int near = -1;
                for (int f = std::max(mf - reach, 1); f <= mf + reach; ++f) {
                    const FrameState *a = t.state_at(f), *b = t.state_at(f - 1);
                    if (a && b && a->script != b->script && spawn_at.count(a->script) &&
                        (near < 0 || std::abs(f - mf) < std::abs(near - mf)))
                        near = f;
                }
                for (int f = near; f >= 0; f = -1) {
                    const SpawnStep *sp = spawn_at[t.state_at(f)->script];
                    char came[96];
                    std::snprintf(came, sizeof came, "\nenemy %02x came in at frame %d (step %05x; click: show it)", sp->type.value, f, sp->at);
                    phase += came;
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        pick_spawn(sp->at);
                        scene_pick_ = -1;
                    }
                }
                if (mf >= t.old_from()) phase += "\n(as it went before the last edit: run it to see it again)";
            } else if (!sections.empty()) {
                phase = "not run since it changed";
            }
            const Thumb *thumb = nullptr;
            for (const Thumb &th_ : thumbs)
                if (m.y >= y_thumb && m.x >= th_.x && m.x < th_.x + thumb_w) thumb = &th_;
            if (thumb && !sections.empty()) {
                const auto sec = std::find_if(sections.begin(), sections.end(),
                                              [&](const Section &x) { return x.start == thumb->frame; });
                ImGui::SetTooltip("%s: frames %d to %d (%s)\nclick to go to its start", sec->name.c_str(), sec->start,
                                  sec->end - 1, frame_time(sec->end - sec->start, hz).c_str());
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) go(thumb->frame + 1);
            } else if (thumb) {
                const std::string what = changes_at(t, thumb->frame);
                ImGui::SetTooltip("keyframe %d (%s): %s\nclick to go there", thumb->frame,
                                  frame_time(thumb->frame, hz).c_str(), what.c_str());
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) go(thumb->frame + 1);
            } else {
                ImGui::SetTooltip("frame %d (%s), %s", mf, frame_time(mf, hz).c_str(), phase.c_str());
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) tl_scrub_ = true;
            }
        } else if (!tl_drag_ && m.y >= y_enemies && enemy_rows) {
            const size_t r = static_cast<size_t>((m.y - y_enemies) / lane_h);
            if (r == 0) {
                int in = 0;
                for (const EnemyLife &l : lives) in += l.first <= mf && mf < life_end(l);
                ImGui::SetTooltip("frame %d: %d enemies in\nclick: %s", mf, in, tl_enemies_open_ ? "close" : "a row for each");
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) tl_enemies_open_ = !tl_enemies_open_;
            } else if (r - 1 < rows_of.size()) {
                const EnemyLife &l = *rows_of[r - 1];
                const int e = life_end(l);
                char from[48] = "";
                if (l.step) std::snprintf(from, sizeof from, "\nsent in by step %05x", l.step);
                std::string how;
                char b[96];
                if (!l.hits.empty()) {
                    how += "\nhit at frame";
                    for (size_t k = 0; k < l.hits.size(); ++k) how += (k ? ", " : l.hits.size() > 1 ? "s " : " ") + std::to_string(l.hits[k]);
                }
                if (l.died >= 0) {
                    std::snprintf(b, sizeof b, "\nshot down at frame %d, %s in", l.died, frame_time(l.died - l.first, hz).c_str());
                    how += b;
                } else if (l.last >= 0) {
                    how += "\nleft, not shot down";
                }
                if (const auto *left = left_by_life(l)) {
                    int fired = 0;
                    for (const auto &[cf, table] : *left) fired += table == 1;
                    std::snprintf(b, sizeof b, "\nthe trace saw it fire %d and leave %d", fired,
                                  static_cast<int>(left->size()) - fired);
                    how += b;
                }
                ImGui::SetTooltip("enemy %02x in slot %d: frames %d to %d (%s)%s%s%s\nclick: go to where it came in; "
                                  "right-click: hide",
                                  l.type, l.slot, l.first, e - 1, frame_time(e - l.first, hz).c_str(),
                                  l.last < 0 ? ", still in" : "", from, how.c_str());
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    go(l.first + 1);
                    if (l.step) {
                        pick_spawn(l.step);
                        scene_pick_ = -1;
                    }
                }
            }
        } else if (!tl_drag_) {
            const size_t r = static_cast<size_t>((m.y - y_lanes) / lane_h);
            if (r < lanes.size()) {
                const Press *hit = nullptr;
                for (const Press &p : presses[r])
                    if (m.x >= fx(p.start) && m.x < std::max(fx(p.end()), fx(p.start) + 2 * s) + 2 * s) hit = &p;
                const Lane &lane = kLanes[static_cast<size_t>(lanes[r])];
                if (hit) {
                    const bool at_end = std::max(fx(hit->end()), fx(hit->start) + 2 * s) - m.x < 5 * s;
                    ImGui::SetTooltip("%s held from frame %d for %d\ndrag: move%s; right-click: take away", lane.name,
                                      hit->start, hit->length, at_end ? " the end" : "");
                    if (at_end) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        tl_drag_ = at_end ? 2 : 1;
                        tl_press_ = *hit;
                        tl_drag_x_ = m.x;
                    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                        t.remove(*hit);
                    }
                } else {
                    ImGui::SetTooltip("frame %d: click to hold %s for %d frames", mf, lane.name, tl_new_length_);
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) t.set(lanes[r], mf, mf + tl_new_length_, true);
                }
            }
        }
    }
    if (tl_scrub_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) go(std::clamp(mf + 1, 0, t.length()));
        else tl_scrub_ = false;
    }
    if (tl_drag_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (drag_by != 0) {
            if (tl_drag_ == 1) {
                t.move(tl_press_, std::max(0, tl_press_.start + drag_by));
            } else {
                const int to = std::max(tl_press_.start + 1, tl_press_.end() + drag_by);
                if (to > tl_press_.end()) t.set(tl_press_.lane, tl_press_.end(), to, true);
                else t.set(tl_press_.lane, to, tl_press_.end(), false);
            }
        }
        tl_drag_ = 0;
    }
    // Ctrl + wheel: zoom about the mouse.
    if (hovered && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        const float at = (m.x - o.x - label_w) / px;
        tl_zoom_ = std::clamp(tl_zoom_ * std::pow(1.25f, ImGui::GetIO().MouseWheel), 0.1f, 16.0f);
        ImGui::SetScrollX(at * tl_zoom_ * s - (m.x - left));
    } else if ((!paused_ || tl_show_now_) && !tl_drag_ && !tl_scrub_ && (now_x > clip_max.x - 8 * s || now_x < left)) {
        // Playing, or gone somewhere: the line in view.
        ImGui::SetScrollX(std::max(0.0f, t.current() * px - (clip_max.x - left) * 0.2f));
    }
    tl_show_now_ = false;
    ImGui::EndChild();
    ImGui::End();
}

// The first frame on the timeline that shows one of the scenes from
// first_scene to last_scene (in a game or a demo), or the frame on screen.
int App::first_frame_of(int first_scene, int last_scene) const {
    const int now = std::max(timeline_.current() - 1, 0);
    for (int f = 0; f < now; ++f)
        if (const FrameState *s = timeline_.state_at(f); s && s->scene >= first_scene && s->scene <= last_scene) return f;
    return now;
}

// The scene's objects (their boxes as the program ROM has them) and where
// its enemies come in, over the game; dragging one moves it in the ROM (an
// object not with an enemy over it: the enemy is dragged).
void App::scene_layout(const std::vector<SceneInfo> &scenes, int scene, ImVec2 origin, float sx, float sy, bool enemy_over,
                       bool covered, bool *took_click) {
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const VideoInfo v = doc_.game().video();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // Not under a HUD part's or a text's box, which has the mouse then.
    const bool over = ImGui::IsItemHovered() && !covered;
    const auto at = [&](int x, int y) { return ImVec2(origin.x + x * sx, origin.y + y * sy); };
    struct Hit {
        u32 step = 0, object = 0;
        std::string what;
    };
    std::optional<Hit> under;
    char buf[160];
    for (const SceneObject &o : sc.objects) {
        if (!o.half_w || o.half_w.value <= 0 || o.half_h.value <= 0) continue;
        const int cx = o.x.value, cy = o.y.value + o.screen_dy;
        const ImVec2 a = at(cx - o.half_w.value, cy - o.half_h.value), b = at(cx + o.half_w.value, cy + o.half_h.value);
        const bool hot = hot_object_ == o.record;
        if (hot) dl->AddRect(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 200), 0, 0, 5.0f * scale_);
        dl->AddRect(a, b, hot ? IM_COL32(130, 255, 255, 255) : o.hidden ? IM_COL32(150, 150, 150, 110) : IM_COL32(80, 190, 255, 150), 0, 0,
                    hot ? 3.0f * scale_ : 1.0f);
        if (over && !enemy_over && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y && (!under || hot)) {
            const int hits = o.hp ? o.hp.value : 0;
            std::snprintf(buf, sizeof buf, "object %02x (record %05x)%s, %d hit%s, at %d,%d\n%s\n"
                          "right-click: everything here (the sprites, the enemies...)", o.type, o.record,
                          o.hidden ? ", hidden" : "", hits, hits == 1 ? "" : "s", cx, cy,
                          o.tiles ? "click: its row in the Objects tab; drag: move it with its tiles, a cell (16 pixels) at a time"
                                  : "click: its row in the Objects tab; drag: move it");
            under = Hit{0, o.record, buf};
        }
    }
    // A mark where enemies come in (on the picture's edge for those that
    // walk in from outside it), one for all that come in at the same place.
    std::map<std::pair<int, int>, std::vector<const SpawnStep *>> points;
    for (const SpawnStep &st : sc.steps)
        if (st.kind == SpawnStep::Kind::Spawn && st.x) points[{st.x.value, st.y.value + st.screen_dy}].push_back(&st);
    const auto clamped = [&](int x, int y) {
        return at(std::clamp(x, 2 - margin_x(v), v.width + margin_x(v) - 3), std::clamp(y, 2 - margin_y(v), v.height + margin_y(v) - 3));
    };
    const auto diamond = [&](ImVec2 c, float r, ImU32 col, bool filled) {
        if (filled) dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), col);
        dl->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y),
                    filled ? IM_COL32(0, 0, 0, 200) : col, filled ? 1.0f : 1.5f * scale_);
    };
    // The enemy picked (on the timeline, in the Enemies tab, on the game):
    // its mark big and thick, a dark edge round it, to tell it among many.
    const auto picked = [&](ImVec2 c, bool filled) {
        const float r = 7.0f * scale_;
        const ImVec2 q[4] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y)};
        dl->AddQuad(q[0], q[1], q[2], q[3], IM_COL32(0, 0, 0, 230), 5.0f * scale_);
        if (filled) dl->AddQuadFilled(q[0], q[1], q[2], q[3], IM_COL32(255, 230, 60, 255));
        dl->AddQuad(q[0], q[1], q[2], q[3], IM_COL32(255, 255, 255, 255), 2.5f * scale_);
    };
    // The enemies on screen that came in from a spawn of the scene: its mark
    // goes with each, a line back to where it came in.
    struct Follow {
        const SpawnStep *st;
        ImVec2 c;
        ImVec2 a, b;  // its picture's box (a == b: none drawn now)
    };
    std::vector<Follow> follows;
    std::vector<u32> on;  // spawns with an enemy on screen
    for (const LivePicture &e : doc_.inspect().enemy_pictures()) {
        const u32 step = timeline_.spawn_step(e.slot, timeline_.current() - 1);
        const auto st = std::find_if(sc.steps.begin(), sc.steps.end(), [&](const SpawnStep &x) { return step && x.at == step; });
        if (st == sc.steps.end()) continue;
        follows.push_back({&*st, clamped(e.x, e.y), at(e.x0, e.y0), at(e.x1, e.y1)});
        on.push_back(step);
    }
    for (const auto &[pos, list] : points) {
        const int x = std::clamp(pos.first, 2 - margin_x(v), v.width + margin_x(v) - 3);
        const auto hot = std::find_if(list.begin(), list.end(), [&](const SpawnStep *st) { return st->at == hot_step_; });
        const ImVec2 c = clamped(pos.first, pos.second);
        const float r = (hot != list.end() ? 7.0f : 3.5f) * scale_;
        const bool hidden = std::all_of(list.begin(), list.end(), [](const SpawnStep *st) { return st->hidden; });
        const ImU32 col = hot != list.end() ? IM_COL32(255, 255, 255, 255)
                          : hidden          ? IM_COL32(150, 150, 150, 200)
                                            : IM_COL32(255, 120, 220, 230);
        // All of them on screen: an outline here, where they came in.
        const bool gone = std::all_of(list.begin(), list.end(), [&](const SpawnStep *st) {
            return std::find(on.begin(), on.end(), st->at) != on.end();
        });
        if (hot != list.end()) picked(c, !gone);
        else diamond(c, r, col, !gone);
        if (pos.first != x) {  // outside: an arrow out to it
            const float d = pos.first < x ? -1.0f : 1.0f;
            dl->AddTriangleFilled(ImVec2(c.x + d * (r + 5 * scale_), c.y), ImVec2(c.x + d * (r + 1), c.y - 3 * scale_),
                                  ImVec2(c.x + d * (r + 1), c.y + 3 * scale_), col);
        }
        if (over && std::fabs(mouse.x - c.x) <= r + 2 && std::fabs(mouse.y - c.y) <= r + 2) {
            const SpawnStep *st = hot != list.end() ? *hot : list.front();
            std::snprintf(buf, sizeof buf, "enemy %02x comes in at %d,%d (step %05x)%s%s\ndrag to move where it comes in",
                          st->type.value, pos.first, pos.second, st->at, st->hidden ? ", hidden" : "",
                          list.size() > 1 ? (", and " + std::to_string(list.size() - 1) + " more here").c_str() : "");
            under = Hit{st->at, 0, buf};
        }
    }
    // The picked one last, over the others.
    std::stable_partition(follows.begin(), follows.end(), [&](const Follow &f) { return f.st->at != hot_step_; });
    for (const Follow &f : follows) {
        const SpawnStep &st = *f.st;
        const bool hot = st.at == hot_step_;
        const ImVec2 from = clamped(st.x.value, st.y.value + st.screen_dy);
        const ImU32 col = hot ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 120, 220, 230);
        const float r = (hot ? 7.0f : 3.5f) * scale_;
        if (hot) {
            // A box round its picture, and the line back thick.
            if (f.a.x < f.b.x) {
                const ImVec2 a(f.a.x - 2 * scale_, f.a.y - 2 * scale_), b(f.b.x + 2 * scale_, f.b.y + 2 * scale_);
                dl->AddRect(a, b, IM_COL32(0, 0, 0, 230), 0, 0, 5.0f * scale_);
                dl->AddRect(a, b, IM_COL32(255, 230, 60, 255), 0, 0, 2.5f * scale_);
            }
            dl->AddLine(from, f.c, IM_COL32(0, 0, 0, 200), 4.0f * scale_);
            dl->AddLine(from, f.c, IM_COL32(255, 255, 255, 255), 2.0f * scale_);
            picked(f.c, true);
        } else {
            dl->AddLine(from, f.c, IM_COL32(255, 120, 220, 90), 1.0f);
            diamond(f.c, r, col, true);
        }
        if (over && std::fabs(mouse.x - f.c.x) <= r + 2 && std::fabs(mouse.y - f.c.y) <= r + 2) {
            std::snprintf(buf, sizeof buf, "enemy %02x of step %05x, where it is now (it came in at %d,%d)\n"
                          "click: its step; drag to move where it comes in", st.type.value, st.at, st.x.value,
                          st.y.value + st.screen_dy);
            under = Hit{st.at, 0, buf};
        }
    }
    if (under) {
        *took_click = true;
        if (!drag_) ImGui::SetTooltip("%s", under->what.c_str());
        if (ImGui::IsItemActivated() && !drag_) start_drag(scene, under->step, under->object, mouse);
    }
    if (drag_) *took_click = true;
}

// The game's scenes, on boards that know their game: each with its enemy
// gauge, where the players walk and its tile maps in the program ROM, its
// enemy script and its objects. New games can begin at any of them, to get
// to it without playing there.
void App::scenes_window() {
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    if (scenes.empty()) return;
    // Over the Editor, leaving its title bar to click.
    ImGui::SetNextWindowPos(ImVec2(984 * scale_, 54 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(608 * scale_, 528 * scale_), ImGuiCond_FirstUseEver);
    // At first (once the windows are docked), for a game with scenes, unless
    // tiles were opened.
    if (focus_scenes_ && !drag_ && ImGui::GetFrameCount() > 2) {
        ImGui::SetNextWindowFocus();
        focus_scenes_ = false;
    }
    if (!ImGui::Begin("Scenes", &show_scenes_)) {
        ImGui::End();
        return;
    }
    const GameState g = doc_.inspect().game_state();
    ImGui::TextDisabled("Now");
    ImGui::SameLine();
    if (g.enemies >= 0) ImGui::Text("%s, %d of %d enemies left", g.section.c_str(), g.enemies_left, g.enemies);
    else ImGui::TextUnformatted(g.section.empty() ? "-" : g.section.c_str());

    // Where new games begin: changing it changes the game, so the timeline
    // runs again from its start.
    const int start = doc_.inspect().start_scene();
    ImGui::SetNextItemWidth(90 * scale_);
    if (ImGui::BeginCombo("New games begin at", scenes[static_cast<size_t>(std::clamp(start, 0, static_cast<int>(scenes.size()) - 1))].name.c_str())) {
        for (size_t i = 0; i < scenes.size(); ++i)
            if (ImGui::Selectable(scenes[i].name.c_str(), static_cast<int>(i) == start)) {
                doc_.inspect().set_start_scene(static_cast<int>(i));
                timeline_.invalidate();
            }
        ImGui::EndCombo();
    }
    item_tooltip("Insert a coin and start: the game begins there.\nSaved with the timeline.");

    // The scene the Enemies and Objects tabs show.
    if (scene_pick_ >= static_cast<int>(scenes.size())) scene_pick_ = -1;
    const int shown = scene_pick_ >= 0 ? scene_pick_ : g.scene;
    ImGui::SameLine();
    ImGui::BeginDisabled(shown < 0);
    char edit[40];
    std::snprintf(edit, sizeof edit, "Edit scene %s", shown >= 0 ? scenes[static_cast<size_t>(shown)].name.c_str() : "");
    if (ImGui::Button(edit)) edit_scene(shown);
    ImGui::EndDisabled();
    item_tooltip("A new game that begins at the scene: a coin and start go in, and the game\n"
                          "stops at the scene's first frame of play, where its enemy script begins.");
    const auto opens = [&](int tab) { return scenes_tab_ == tab ? ImGuiTabItemFlags_SetSelected : 0; };
    if (ImGui::BeginTabBar("scene tabs")) {
        if (ImGui::BeginTabItem("Scenes", nullptr, opens(0))) {
            scene_list(scenes, g, shown);
            ImGui::EndTabItem();
        }
        char label[48];
        std::snprintf(label, sizeof label, "Enemies %s###enemies", shown >= 0 ? scenes[static_cast<size_t>(shown)].name.c_str() : "");
        if (ImGui::BeginTabItem(label, nullptr, opens(1))) {
            enemies_tab(scenes, g, shown);
            ImGui::EndTabItem();
        }
        std::snprintf(label, sizeof label, "Objects %s###objects", shown >= 0 ? scenes[static_cast<size_t>(shown)].name.c_str() : "");
        if (ImGui::BeginTabItem(label, nullptr, opens(2))) {
            objects_tab(scenes, shown);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        scenes_tab_ = -1;
    }
    ImGui::End();
}

// A new game throws the timeline's presses away (no undo for the timeline
// yet): asked first. Its own popup, not the Scenes window's: Flow asks too,
// with Scenes behind another tab.
void App::scene_ask_popup() {
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    if (scenes.empty()) {
        scene_ask_ = -1;
        return;
    }
    if (scene_ask_ >= 0 && !ImGui::IsPopupOpen("New game at a scene?")) ImGui::OpenPopup("New game at a scene?");
    if (ImGui::BeginPopupModal("New game at a scene?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const int ask = std::clamp(scene_ask_, 0, static_cast<int>(scenes.size()) - 1);
        ImGui::Text("%s isn't on the timeline. A new game that begins there throws away what was played\n"
                    "on the timeline, and it can't come back (save the timeline first to keep it).",
                    scenes[static_cast<size_t>(ask)].name.c_str());
        if (ImGui::Button("New game there")) {
            new_game_at(ask);
            scene_ask_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            scene_ask_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// The scene on the game: where the timeline first plays it, else a new game
// that begins there.
// The frame a scene on the timeline is shown at (a frame to seek to): once
// its intro is over and the picture's text is right (kSceneSettle); -1
// while it isn't.
int App::scene_shown_at(const Section &x) const {
    bool intro = false;
    for (int f = x.start; f < x.end; ++f) {
        const FrameState *st = timeline_.state_at(f);
        if (!st) continue;
        if (st->intro) intro = true;
        else if (intro) return f + kSceneSettle + 1 <= x.end ? f + kSceneSettle + 1 : -1;
    }
    if (intro) return -1;
    // The board can't tell: once the colours are in (kSceneFadeFrom).
    int begins = -1;
    bool faded = false;
    for (int f = x.start; f < x.end; ++f) {
        const FrameState *st = timeline_.state_at(f);
        if (!st) continue;
        if (begins < 0) {
            if (!st->script) continue;
            begins = f;
        }
        if (st->fading) faded = true;
        else if (faded || f >= begins + kSceneFadeFrom) return f + 1;
    }
    return -1;
}

// Edit scene: a new game that begins at the scene, stopped where its colours
// are in, whether the timeline has played it or not.
void App::edit_scene(int scene) {
    if (timeline_has_only_a_new_game()) new_game_at(scene);
    else scene_ask_ = scene;
}

void App::go_to_scene(int scene) {
    for (const Section &x : timeline_.sections())
        if (x.scene == scene && !x.name.starts_with("demo")) {
            scene_goal_ = -1;
            paused_ = true;
            const int at = scene_shown_at(x);
            go_to(at >= 0 ? at : x.end);
            tl_show_now_ = true;
            return;
        }
    // Asked unless the timeline holds no more than a new game's coin and start.
    if (timeline_has_only_a_new_game()) new_game_at(scene);
    else scene_ask_ = scene;
}

// Whether the timeline holds nothing played but a new game's coin and start
// (new_game_at()), so a new game throws nothing away.
bool App::timeline_has_only_a_new_game() const {
    for (size_t l = 0; l < kLanes.size(); ++l) {
        const std::vector<Press> p = timeline_.presses(static_cast<int>(l));
        const std::string_view name = kLanes[l].name;
        const int at = name == "coin1" ? kSceneCoinAt : name == "start1" ? kSceneStartAt : -1;
        if (!p.empty() && !(at >= 0 && p.size() == 1 && p[0].start == at && p[0].length == 6)) return false;
    }
    return true;
}

// A new game set to begin at `scene`: a coin and start on the timeline, as a
// player would put them in, then reach_scene() runs it on to the scene.
void App::new_game_at(int scene) {
    for (const auto &[f, a] : ending_pokes_) timeline_.unpoke(f, a);
    ending_pokes_.clear();
    doc_.inspect().set_start_scene(scene);
    timeline_.cut(0);
    timeline_.invalidate();
    go_to(0);
    const auto lane = [](const char *name) {
        for (size_t i = 0; i < kLanes.size(); ++i)
            if (std::string_view(kLanes[i].name) == name) return static_cast<int>(i);
        return -1;
    };
    timeline_.set(lane("coin1"), kSceneCoinAt, kSceneCoinAt + 6, true);
    timeline_.set(lane("start1"), kSceneStartAt, kSceneStartAt + 6, true);
    scene_goal_ = scene;
    paused_ = false;
}

// A new game at the last scene, run on into ending `which` (GameFlow::endings).
void App::play_ending(int which) {
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    if (scenes.empty() || which < 0 || which >= static_cast<int>(flow_.endings.size())) return;
    new_game_at(static_cast<int>(scenes.size()) - 1);
    ending_goal_ = which;
}

// Runs a new game on, a few frames each time, until its scene begins, then
// stops there. False when there's none to reach.
bool App::reach_scene() {
    if (scene_goal_ < 0) return false;
    const auto stop = [&](int at) {
        if (at >= 0) go_to(at);
        scene_goal_ = -1;
        paused_ = true;
        tl_show_now_ = true;
        // On into an ending: the scene cleared as its play begins, with its
        // players in, written into the RAM there.
        if (at >= 0 && ending_goal_ >= 0 && ending_goal_ < static_cast<int>(flow_.endings.size())) {
            const GameFlow::Ending &e = flow_.endings[static_cast<size_t>(ending_goal_)];
            const RamView ram = doc_.inspect().work_ram();
            for (const GameFlow::Write &w : e.writes) {
                timeline_.poke(at, w.address, static_cast<u8>((ram.byte(w.address) & w.keep) | w.set));
                ending_pokes_.push_back({at, w.address});
            }
            traced_.stale = true;
            paused_ = false;
            message("Plays on into the ending: " + e.name + ".");
        }
        ending_goal_ = -1;
        return true;
    };
    for (int n = 0; n < 12; ++n) {
        timeline_.advance(Inputs{});
        for (const Section &x : timeline_.sections()) {
            if (x.scene != scene_goal_ || x.name.starts_with("demo")) continue;
            if (const int at = scene_shown_at(x); at >= 0) return stop(at);
        }
        if (timeline_.current() > kSceneStartAt + kSceneWithin) {
            message("The game didn't get to the scene: play to it, or set New games begin at.");
            return stop(-1);
        }
    }
    return true;
}

void App::scene_list(const std::vector<SceneInfo> &scenes, const GameState &g, int shown) {
    // Where each scene is on the timeline (the first time it comes).
    const std::vector<Section> sections = timeline_.sections();
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    ImGui::TextDisabled("Click a scene to see it on the game, with its enemies and objects.");
    // Up and Down: the scene before or after, on the game where the timeline
    // has it (or a new game is all it has), else in the tabs only.
    if (const int to = list_key(scene_pick_ >= 0 ? scene_pick_ : shown, static_cast<int>(scenes.size())); to >= 0) {
        scene_pick_ = to;
        scroll_to_scene_ = to;
        const bool played = std::any_of(sections.begin(), sections.end(),
                                        [&](const Section &x) { return x.scene == to && !x.name.starts_with("demo"); });
        if (played || timeline_has_only_a_new_game()) go_to_scene(to);
    }
    // New scenes, after the one picked.
    {
        const bool any = shown >= 0 && shown < static_cast<int>(scenes.size());
        const std::string name = any ? scenes[static_cast<size_t>(shown)].name : "";
        ImGui::BeginDisabled(!any);
        if (ImGui::Button(("Duplicate " + name).c_str())) add_scene(shown, false);
        item_tooltip("A copy of the scene right after it: the game plays it next. Its enemy script is its own "
                              "(and most enemies' first move, where they come in; the others share it with the scene); "
                              "it has the scene's maps, objects, colours, rank and bosses' gauge. No stage title "
                              "before it. In the free space (PCB-compatible); one undo step.");
        ImGui::SameLine();
        if (ImGui::Button(("Add empty scene after " + name).c_str())) add_scene(shown, true);
        item_tooltip("A new scene right after it that looks as it does (maps, objects, colours) with no "
                              "enemies: its script is a stop and Enemies is 0, so it ends at once (a boss scene's "
                              "boss still comes: the scene's routine of each frame sends it). Put enemies in from the "
                              "Step library (Enemies tab), then set Enemies to how many to beat.");
        // The game's order of the scenes, and a stage's card before one.
        const int n = static_cast<int>(scenes.size());
        std::vector<int> order(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) order[static_cast<size_t>(i)] = i;
        if (ImGui::ArrowButton("##up", ImGuiDir_Up) && any && shown > 0) {
            std::swap(order[static_cast<size_t>(shown)], order[static_cast<size_t>(shown) - 1]);
            arrange_scenes(order, shown - 1);
        }
        item_tooltip("The game plays it before the scene before it.");
        ImGui::SameLine();
        if (ImGui::ArrowButton("##down", ImGuiDir_Down) && any && shown + 1 < n) {
            std::swap(order[static_cast<size_t>(shown)], order[static_cast<size_t>(shown) + 1]);
            arrange_scenes(order, shown + 1);
        }
        item_tooltip("The game plays it after the scene after it.");
        ImGui::SameLine();
        if (ImGui::Button(("Take out " + name).c_str()) && any && n > 1) {
            order.erase(order.begin() + shown);
            arrange_scenes(order, std::min(shown, n - 2));
        }
        item_tooltip("The game doesn't play it (its setup and script stay in the ROM, unused; Undo puts it "
                              "back). A scene an attract mode demo plays can't go.");
        ImGui::SameLine();
        bool card = any && scenes[static_cast<size_t>(shown)].card;
        if (ImGui::Checkbox("Stage card", &card)) {
            ScriptWrites out;
            std::string error;
            if (!doc_.inspect().set_stage_card(shown, card, free_from(), out, error)) message(error);
            else scene_writes(out, 0);
        }
        item_tooltip("A stage's card before it, in a game: the picture with the stage's title (that of the "
                              "stage it has its colours, rank and bosses' gauge from), its sound and fades.");
        ImGui::EndDisabled();
    }
    if (!ImGui::BeginTable("scenes", 7, flags)) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("#");
    ImGui::TableSetupColumn("Scene");
    ImGui::TableSetupColumn("Enemies", ImGuiTableColumnFlags_WidthFixed, 56 * scale_);
    ImGui::TableSetupColumn("Walk x");
    ImGui::TableSetupColumn("Maps (BG, FG)");
    ImGui::TableSetupColumn("Colours");
    ImGui::TableSetupColumn("On the timeline", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < scenes.size(); ++i) {
        const SceneInfo &sc = scenes[i];
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(i));
        index_cell(i);
        ImGui::TableNextColumn();
        char name[32];
        std::snprintf(name, sizeof name, "%s%s", sc.name.c_str(), g.scene == static_cast<int>(i) ? " *" : "");
        if (ImGui::Selectable(name, shown == static_cast<int>(i), ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
            scene_pick_ = static_cast<int>(i);
            if (!game_lock_) go_to_scene(static_cast<int>(i));
        }
        if (scroll_to_scene_ == static_cast<int>(i)) {
            ImGui::SetScrollHereY(0.5f);
            scroll_to_scene_ = -1;
        }
        std::string more;
        if (sc.added) {
            // SceneInfo::look is a place in the game's own tables: the game's scene there.
            const auto from = std::find_if(scenes.begin(), scenes.end(), [&](const SceneInfo &o) { return !o.added && o.look == sc.look; });
            more += "\nadded in the editor: it has the rank, stage card and bosses' gauge of " +
                    (from != scenes.end() ? from->name : std::string("the scene it was made from"));
        }
        if (g.scene == static_cast<int>(i)) more += "\n*: on screen";
        item_tooltip("its entry in the scene table: %05x\nthe routine that sets it up: %05x\n%zu objects, %zu script steps%s",
                              sc.entry, sc.setup, sc.objects.size(), sc.steps.size(), more.c_str());
        ImGui::TableNextColumn();
        if (int v = 0; rom_input("##gauge", sc.gauge, 0, &v)) set_rom(sc.gauge, std::clamp(v, 0, 255), static_cast<int>(i));
        item_tooltip("The enemy gauge: how many enemies the players beat to end the scene (0: it ends at once).");
        ImGui::TableNextColumn();
        ImGui::Text("%d-%d", sc.left, sc.right);
        ImGui::TableNextColumn();
        for (int layer = 0; layer < 2; ++layer) {
            if (layer) ImGui::SameLine();
            const auto m = std::find_if(sc.maps.begin(), sc.maps.end(), [&](const SceneMap &x) { return x.layer == layer; });
            if (m == sc.maps.end()) {
                ImGui::TextDisabled("kept ");
                item_tooltip("Its setup loads none: it keeps the map the scene before left.");
                continue;
            }
            char label[32], popup[16];
            std::snprintf(label, sizeof label, "%05x##map%d", m->address, layer);
            std::snprintf(popup, sizeof popup, "maps%d", layer);
            if (ImGui::SmallButton(label)) ImGui::OpenPopup(popup);
            item_tooltip("Its %s map (16 x 16 cells) in the program ROM. Click: another scene's, or a copy "
                                  "of its own to paint (Tilemaps).", layer ? "foreground" : "background");
            if (ImGui::BeginPopup(popup)) {
                u32 to = ~0u;
                if (ImGui::Selectable("A copy of its own")) to = 0;
                item_tooltip("Into the free space: painting it changes this scene alone.");
                ImGui::Separator();
                std::vector<u32> seen;
                for (const SceneInfo &o : scenes)
                    for (const SceneMap &x : o.maps) {
                        if (x.layer != layer || std::find(seen.begin(), seen.end(), x.address) != seen.end()) continue;
                        seen.push_back(x.address);
                        std::string who;
                        for (const SceneInfo &q : scenes)
                            for (const SceneMap &y : q.maps)
                                if (y.layer == layer && y.address == x.address) who += (who.empty() ? "" : ", ") + q.name;
                        char item[160];
                        std::snprintf(item, sizeof item, "%05x  %s", x.address, who.c_str());
                        if (ImGui::Selectable(item, x.address == m->address)) to = x.address;
                    }
                ImGui::EndPopup();
                if (to != ~0u && to != m->address) {
                    ScriptWrites out;
                    std::string error;
                    if (!doc_.inspect().set_scene_map(static_cast<int>(i), layer, to, free_from(), out, error)) message(error);
                    else scene_writes(out, first_frame_of(static_cast<int>(i), static_cast<int>(i)));
                }
            }
        }
        ImGui::TableNextColumn();
        if (sc.colours) {
            char label[32];
            std::snprintf(label, sizeof label, "%05x##colours", sc.colours);
            if (ImGui::SmallButton(label)) ImGui::OpenPopup("colours");
            item_tooltip("Its colours (0x600 bytes) in the program ROM, which its setup loads. Click: "
                                  "another scene's, or a copy of its own (then Palette, Load changes them for it "
                                  "alone).");
            if (ImGui::BeginPopup("colours")) {
                u32 to = ~0u;
                if (ImGui::Selectable("A copy of its own")) to = 0;
                ImGui::Separator();
                std::vector<u32> seen;
                for (const SceneInfo &o : scenes) {
                    if (!o.colours || std::find(seen.begin(), seen.end(), o.colours) != seen.end()) continue;
                    seen.push_back(o.colours);
                    std::string who;
                    for (const SceneInfo &q : scenes)
                        if (q.colours == o.colours) who += (who.empty() ? "" : ", ") + q.name;
                    char item[160];
                    std::snprintf(item, sizeof item, "%05x  %s", o.colours, who.c_str());
                    if (ImGui::Selectable(item, o.colours == sc.colours)) to = o.colours;
                }
                ImGui::EndPopup();
                if (to != ~0u && to != sc.colours) {
                    ScriptWrites out;
                    std::string error;
                    if (!doc_.inspect().set_scene_colours(static_cast<int>(i), to, free_from(), out, error)) message(error);
                    else scene_writes(out, first_frame_of(static_cast<int>(i), static_cast<int>(i)));
                }
            }
        } else {
            ImGui::TextDisabled("-");
        }
        ImGui::TableNextColumn();
        const auto at = std::find_if(sections.begin(), sections.end(),
                                     [&](const Section &x) { return x.scene == static_cast<int>(i) && !x.name.starts_with("demo"); });
        if (at != sections.end()) {
            if (ImGui::SmallButton("go")) {
                paused_ = true;
                go_to(at->start + 1);
                tl_show_now_ = true;
            }
            ImGui::SameLine();
            ImGui::Text("frame %d", at->start);
        } else {
            ImGui::TextDisabled("not reached");
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

namespace {
// A slot's field as its SlotField says to show it.
int bcd_to_int(u32 v) {
    int n = 0;
    for (int shift = 28; shift >= 0; shift -= 4) n = n * 10 + static_cast<int>(std::min<u32>((v >> shift) & 15, 9));
    return n;
}

// The points a life gave, all told (BCD digits to a number).
int points_of(const SlotLife &l) {
    int n = 0;
    for (const auto &[when, bcd] : l.points) n += bcd_to_int(bcd);
    return n;
}

u32 int_to_bcd(int n) {
    u32 v = 0;
    n = std::clamp(n, 0, 99999999);
    for (int shift = 0; shift < 32; shift += 4, n /= 10) v |= static_cast<u32>(n % 10) << shift;
    return v;
}
// `value` as the field holds it: a byte, a word (signed) or a long.
std::string field_text(u32 value, int size, SlotField::Shown shown) {
    char buf[32];
    const s32 n = size == 1 ? static_cast<s32>(value & 0xff)
                : size == 2 ? static_cast<s16>(value)
                            : static_cast<s32>(value);
    switch (shown) {
    case SlotField::Shown::Hex: std::snprintf(buf, sizeof buf, size == 1 ? "%02X" : "%04X", static_cast<unsigned>(value)); break;
    case SlotField::Shown::Fixed: std::snprintf(buf, sizeof buf, "%.6g", n / 65536.0); break;
    case SlotField::Shown::Bcd: std::snprintf(buf, sizeof buf, "%d", bcd_to_int(value)); break;
    default: std::snprintf(buf, sizeof buf, "%d", n); break;
    }
    return buf;
}
}  // namespace

bool App::dumped_value(const RomValue &v, int *was) const {
    const std::span<const u8> d = doc_.dumped_region("maincpu");
    if (!v || v.address + static_cast<u32>(v.size) > d.size()) return false;
    // In the free space the dump ends with (a script written there): no
    // value of the dump's.
    if (v.address >= free_from()) return false;
    u32 n = 0;
    for (int i = 0; i < v.size; ++i) n = n << 8 | d[v.address + static_cast<u32>(i)];
    *was = v.size == 1 ? static_cast<int>(n) : v.size == 2 ? static_cast<int>(static_cast<s16>(n)) : static_cast<int>(n);
    return true;
}

void App::edit_gesture() {
    if (ImGui::IsItemActivated()) doc_.begin_edit();
    // Next frame: the value typed can still land as it lets go.
    if (ImGui::IsItemDeactivated()) end_edit_soon_ = true;
}

bool App::rom_input(const char *id, const RomValue &v, int shown_dy, int *out, bool hex, float width) {
    if (!v) return false;
    int was = v.value;
    const bool changed = dumped_value(v, &was) && was != v.value;
    if (changed) ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(112, 78, 24, 255));
    int value = v.value + shown_dy;
    ImGui::SetNextItemWidth(width);
    bool edited = hex ? ImGui::InputScalar(id, ImGuiDataType_S32, &value, nullptr, nullptr, "%02X",
                                           ImGuiInputTextFlags_CharsHexadecimal)
                      : ImGui::DragInt(id, &value, 0.25f);
    if (changed) ImGui::PopStyleColor();
    edit_gesture();
    if (changed) {
        item_tooltip(hex ? "Changed: the dump has %02X. Right-click: put it back." : "Changed: the dump has %d. Right-click: put it back.",
                              was + shown_dy);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            value = was + shown_dy;
            edited = true;
        }
    }
    if (!edited) return false;
    *out = value - shown_dy;
    return true;
}

bool App::field_input(const char *id, const RomValue &v, SlotField::Shown shown, int *out, float width) {
    if (shown == SlotField::Shown::Number && v.size < 4) return rom_input(id, v, 0, out, false, width);
    int was = v.value;
    const bool changed = dumped_value(v, &was) && was != v.value;
    if (changed) ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(112, 78, 24, 255));
    ImGui::SetNextItemWidth(width);
    bool edited = false;
    int value = v.value;
    switch (shown) {
    case SlotField::Shown::Hex: {
        u32 x = static_cast<u32>(v.value) & (v.size == 1 ? 0xffu : v.size == 2 ? 0xffffu : ~0u);
        edited = ImGui::InputScalar(id, ImGuiDataType_U32, &x, nullptr, nullptr, v.size == 1 ? "%02X" : "%04X",
                                    ImGuiInputTextFlags_CharsHexadecimal);
        value = static_cast<int>(x);
        break;
    }
    case SlotField::Shown::Fixed: {
        double x = v.value / 65536.0;
        edited = ImGui::DragScalar(id, ImGuiDataType_Double, &x, 1.0f / 64, nullptr, nullptr, "%.6g");
        value = static_cast<int>(std::lround(std::clamp(x, -32768.0, 32767.99) * 65536.0));
        break;
    }
    case SlotField::Shown::Bcd: {
        int x = bcd_to_int(static_cast<u32>(v.value));
        edited = ImGui::DragInt(id, &x, 1.0f, 0, 99999999);
        value = static_cast<int>(int_to_bcd(x));
        break;
    }
    default: edited = ImGui::DragInt(id, &value, 0.25f); break;
    }
    if (changed) ImGui::PopStyleColor();
    edit_gesture();
    if (changed) {
        item_tooltip("Changed: the dump has %s. Right-click: put it back.",
                              field_text(static_cast<u32>(was), v.size, shown).c_str());
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            value = was;
            edited = true;
        }
    }
    if (!edited) return false;
    *out = value;
    return true;
}

// A scene's enemy script, step by step: what comes, after how long, and
// where. The numbers change the program ROM in place.
// A step dragged from the step library: its bytes, as ScriptItem has them.
struct NewStepPayload {
    u8 size = 0;
    u8 bytes[10] = {};
};

// A table cell's pieces (words, inputs, links) put one after another, going
// on to a new line where its room ends: nothing of it is cut off, however
// narrow the cell. `right` is where the room ends, on screen.
class CellFlow {
public:
    explicit CellFlow(float right) : left_(ImGui::GetCursorScreenPos().x), right_(right) {}

    // Before a piece `w` wide: on the line with the last, `gap` after it,
    // where it has the room.
    void next(float w, float gap) {
        if (!fresh_ && ImGui::GetItemRectMax().x + gap + w <= right_) ImGui::SameLine(0, gap);
        fresh_ = false;
        ImGui::AlignTextToFramePadding();
    }

    // What comes next begins a line.
    void line() { fresh_ = true; }

    // A text, by its words: as many on each line as it has room for.
    void text(const char *b, const char *e = nullptr, float gap = 0, bool disabled = false) {
        if (!e) e = b + std::strlen(b);
        while (b < e) {
            bool same = !fresh_;
            const char *cut = fit(b, e, right_ - (fresh_ ? left_ : ImGui::GetItemRectMax().x + gap));
            if (cut == b) {
                // Not a word of it on this line: the next, with a word at least.
                same = false;
                while (b < e && *b == ' ') ++b;
                if (b == e) break;
                cut = fit(b, e, right_ - left_);
                while (cut == b || (cut < e && *cut != ' ' && cut[-1] != ' ')) ++cut;
            }
            if (same) ImGui::SameLine(0, gap);
            ImGui::AlignTextToFramePadding();
            if (disabled) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextUnformatted(b, cut);
            if (disabled) ImGui::PopStyleColor();
            fresh_ = false;
            b = cut;
            gap = 0;
        }
    }

private:
    // The end of the last word of [b, e) that is within `w` of b (b: none).
    static const char *fit(const char *b, const char *e, float w) {
        const char *best = b;
        for (const char *p = b + 1; p <= e; ++p) {
            if (p != e && *p != ' ') continue;
            if (ImGui::CalcTextSize(b, p).x > w) break;
            best = p;
        }
        return best;
    }

    float left_, right_;
    bool fresh_ = true;
};

// A handle to drag by, two dots by three, in the middle of [min, max]: lit
// while it's under the mouse or held, with the cursor that says it moves.
static void draw_grip(ImVec2 min, ImVec2 max, bool hot, float scale) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 col = ImGui::GetColorU32(hot ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const ImVec2 c((min.x + max.x) / 2, (min.y + max.y) / 2);
    const float gap = 4 * scale, r = 1.25f * scale;
    for (int x = 0; x < 2; ++x)
        for (int y = -1; y <= 1; ++y) dl->AddCircleFilled(ImVec2(c.x + (x - 0.5f) * gap, c.y + y * gap), r, col);
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
}

// The script's steps as they'll be when `moving` (steps of it, in the
// list's order) go before row `before` of `steps` (steps.size(): at the
// end) with `news` after them, and `out` are taken out.
static ScriptEdit laid_out(const std::vector<SpawnStep> &steps, const std::vector<u32> &moving,
                           const std::vector<ScriptItem> &news, size_t before, const std::vector<u32> &out = {}) {
    const auto has = [](const std::vector<u32> &v, u32 a) { return std::find(v.begin(), v.end(), a) != v.end(); };
    ScriptEdit e;
    for (size_t r = 0; r <= steps.size(); ++r) {
        if (r == before) {
            for (u32 a : moving) e.order.push_back({a, {}, 0});
            for (const ScriptItem &n : news) e.order.push_back(n);
        }
        if (r < steps.size() && !has(moving, steps[r].at) && !has(out, steps[r].at)) e.order.push_back({steps[r].at, {}, 0});
    }
    return e;
}

// Whether an edit's order is the script as it is.
static bool same_order(const std::vector<SpawnStep> &steps, const ScriptEdit &e) {
    if (e.order.size() != steps.size()) return false;
    for (size_t i = 0; i < steps.size(); ++i)
        if (e.order[i].at != steps[i].at) return false;
    return true;
}

void App::enemies_tab(const std::vector<SceneInfo> &scenes, const GameState &g, int scene) {
    enemies_scene_ = scene;
    if (scene < 0) {
        ImGui::TextDisabled("No scene on screen: pick one in the Scenes tab.");
        return;
    }
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    if (sc.steps.empty()) {
        ImGui::TextDisabled("Its enemy script wasn't found.");
        return;
    }
    using K = SpawnStep::Kind;
    const std::vector<SpawnStep> &steps = sc.steps;
    const std::vector<RamName> names = doc_.inspect().ram_names();
    const auto in_sel = [&](u32 at) { return std::find(step_sel_.begin(), step_sel_.end(), at) != step_sel_.end(); };
    ImGui::TextWrapped("The game runs these steps from %05x as the scene begins, top to bottom: an enemy, then the "
                       "frames until the next step (fewer with two players or few enemies left). X and Y are where it "
                       "comes in, on the picture. Drag a number, or click it and type. Edits change the program ROM "
                       "in place (PCB-compatible). The arrows on the left go from a step that jumps to where it goes: "
                       "blue always, green when its condition holds.", sc.script);
    // The spawns picked (Ctrl+click picks more, Shift+click a run), in the
    // script's order, and what to do with them, once the table is drawn.
    std::vector<u32> picked;
    for (const SpawnStep &st : steps)
        if (st.kind == K::Spawn && in_sel(st.at)) picked.push_back(st.at);
    std::optional<ScriptEdit> edit;
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::Button("Hide")) edit = ScriptEdit{picked, {}, {}};
    item_tooltip("The game waits as it would after them, and sends them in no more.");
    ImGui::SameLine();
    if (ImGui::Button("Show")) edit = ScriptEdit{{}, picked, {}};
    ImGui::SameLine();
    if (ImGui::Button("Copy")) edit = ScriptEdit{{}, {}, picked};
    item_tooltip("Each comes in twice: a copy with it, a little to the right, with moves of its own to drag "
                          "where you like.");
    ImGui::EndDisabled();
    // Every enemy of the scene.
    std::vector<u32> shown_all, hidden_all;
    for (const SpawnStep &st : steps)
        if (st.kind == K::Spawn) (st.hidden ? hidden_all : shown_all).push_back(st.at);
    ImGui::SameLine(0, 14 * scale_);
    ImGui::BeginDisabled(shown_all.empty());
    if (ImGui::Button("Hide all")) edit = ScriptEdit{shown_all, {}, {}};
    ImGui::EndDisabled();
    item_tooltip("Every enemy of the scene: the game waits as it would, and sends none in.");
    ImGui::SameLine();
    ImGui::BeginDisabled(hidden_all.empty());
    if (ImGui::Button("Show all")) edit = ScriptEdit{{}, hidden_all, {}};
    ImGui::EndDisabled();
    item_tooltip("Every enemy of the scene hidden comes in again.");
    // Every enemy but those picked.
    std::vector<u32> others;
    for (u32 a : shown_all)
        if (!in_sel(a)) others.push_back(a);
    ImGui::SameLine();
    ImGui::BeginDisabled(picked.empty() || others.empty());
    if (ImGui::Button("Hide others")) edit = ScriptEdit{others, {}, {}};
    ImGui::EndDisabled();
    item_tooltip("Every enemy of the scene but those picked: only they come in.");
    if (picked.empty()) {
        hint_after("Pick enemies (Ctrl+click, Shift+click) to hide, show or copy them.");
    } else {
        ImGui::SameLine();
        ImGui::TextDisabled("%zu picked", picked.size());
    }
    item_tooltip("Hide, Show and Copy write the script again, whole, in the program ROM's free space (its "
                          "0xff bytes) and point the scene at it, so it runs on the PCB too. One undo step.");

    // The order: the steps picked (of every kind, in the list's order) up,
    // down, or taken out.
    std::vector<u32> sel_rows, rows;
    for (const SpawnStep &st : steps) {
        rows.push_back(st.at);
        if (in_sel(st.at)) sel_rows.push_back(st.at);
    }
    const auto in_order = [&](const std::vector<u32> &order) {
        ScriptEdit e;
        for (u32 a : order) e.order.push_back({a, {}, 0});
        return e;
    };
    ImGui::BeginDisabled(sel_rows.empty() || in_sel(rows.front()));
    if (ImGui::Button("Up")) {
        for (size_t r = 1; r < rows.size(); ++r)
            if (in_sel(rows[r]) && !in_sel(rows[r - 1])) std::swap(rows[r], rows[r - 1]);
        edit = in_order(rows);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(sel_rows.empty() || in_sel(rows.back()));
    if (ImGui::Button("Down")) {
        for (size_t r = rows.size() - 1; r-- > 0;)
            if (in_sel(rows[r]) && !in_sel(rows[r + 1])) std::swap(rows[r], rows[r + 1]);
        edit = in_order(rows);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(sel_rows.empty() || sel_rows.size() == steps.size());
    if (ImGui::Button("Take out")) edit = laid_out(steps, {}, {}, steps.size(), sel_rows);
    ImGui::EndDisabled();
    item_tooltip("The steps picked go: what went to one goes to the step after it.");
    ImGui::SameLine();
    if (ImGui::Button("Step library...")) {
        show_library_ = true;
        focus_library_ = true;
    }
    item_tooltip("Enemies, waits, conditions, go to and stop, from every scene: drag one into this list.");
    hint_after("Drag steps by their handles to move them (Ctrl+click picks more).");
    item_tooltip("Up, Down, Take out and a drag write the script again in the new order, in the free space "
                          "(PCB-compatible), the scene starting with the step at the top; one undo step. A step "
                          "nothing gets to any more (after a stop, say) leaves the list.");

    // Playing the script a step at a time, on the scene on screen.
    const bool here = g.scene == scene && g.script;
    std::map<u32, int> row_of;
    for (size_t i = 0; i < steps.size(); ++i) row_of[steps[i].at] = static_cast<int>(i);
    const auto run_to = [&](u32 to) {
        step_run_ = StepRun{scene, g.script, to, 0};
        paused_ = false;
    };
    if (step_run_) {
        if (ImGui::Button("Stop")) {
            step_run_.reset();
            paused_ = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled(step_run_->to ? "playing to step %05x..." : "playing to the next step...", step_run_->to);
    } else {
        ImGui::BeginDisabled(!here);
        if (ImGui::Button("Next step")) run_to(0);
        item_tooltip("The game plays on until the script runs the step it is at (green), then pauses: "
                              "its If steps then test the RAM as it is, which you can change on their rows.");
        ImGui::SameLine();
        const bool to_pick = here && row_of.count(hot_step_) && hot_step_ != g.script;
        ImGui::BeginDisabled(!to_pick);
        if (ImGui::Button("Play to the picked step")) run_to(hot_step_);
        item_tooltip("The game plays on until the script gets to the step picked (or sends its enemy in), then pauses.");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        char next[96];
        if (!here) {
            std::snprintf(next, sizeof next, "%s", g.scene == scene ? "The script isn't running." : "Its scene isn't on screen.");
        } else if (const auto r = row_of.find(g.script); r != row_of.end()) {
            std::snprintf(next, sizeof next, "Next: step %d (%05x), in %d frames", r->second + 1, g.script, g.script_wait);
        } else {
            std::snprintf(next, sizeof next, "Next: %05x, in %d frames", g.script, g.script_wait);
        }
        hint_after(next);
    }

    // A step double-clicked in the step library: after the step picked.
    if (library_insert_) {
        const auto r = row_of.find(hot_step_);
        edit = laid_out(steps, {}, {*library_insert_}, r == row_of.end() ? steps.size() : static_cast<size_t>(r->second) + 1);
        library_insert_.reset();
    }

    // When each step ran, as the timeline played the scene (the first time):
    // where the script is at the end of each frame says which it ran.
    const double hz = doc_.game().video().refresh_hz;
    std::unordered_map<u32, int> ran_at;
    int scene_from = 0, scene_to = 0;
    if (scene_frames(scene, &scene_from, &scene_to)) {
        std::vector<u32> path;
        // The steps from `at` that run in a frame and leave the script at `to`.
        std::function<bool(u32, u32, int)> walk = [&](u32 at, u32 to, int depth) {
            const auto r = row_of.find(at);
            if (depth > 64 || r == row_of.end()) return false;
            const size_t i = static_cast<size_t>(r->second);
            const SpawnStep &st = steps[i];
            const u32 next = i + 1 < steps.size() ? steps[i + 1].at : 0;
            const auto on = [&](u32 n) { return n == to || walk(n, to, depth + 1); };
            path.push_back(at);
            bool ok = false;
            switch (st.kind) {
            case K::Spawn: ok = st.wait.value > 0 ? next == to : on(next); break;
            case K::Wait: ok = next == to; break;
            case K::Goto: ok = on(st.target); break;
            case K::If: ok = on(st.target) || on(next); break;
            case K::End: break;
            }
            if (!ok) path.pop_back();
            return ok;
        };
        for (int f = scene_from + 1; f < scene_to; ++f) {
            const FrameState *a = timeline_.state_at(f - 1), *b = timeline_.state_at(f);
            if (!a || !b || a->script == b->script || !row_of.count(a->script)) continue;
            path.clear();
            if (walk(a->script, b->script, 0))
                for (u32 at : path) ran_at.emplace(at, f);
        }
    }

    // The jumps, each in a lane of its own where they overlap, the shortest
    // nearest the steps.
    struct Jump {
        int from = 0, to = 0;
        bool always = false;
        int lane = 0;
    };
    std::vector<Jump> jumps;
    for (size_t i = 0; i < steps.size(); ++i)
        if ((steps[i].kind == K::Goto || steps[i].kind == K::If) && row_of.count(steps[i].target))
            jumps.push_back({static_cast<int>(i), row_of[steps[i].target], steps[i].kind == K::Goto});
    std::sort(jumps.begin(), jumps.end(), [](const Jump &a, const Jump &b) {
        return std::abs(a.to - a.from) < std::abs(b.to - b.from);
    });
    std::vector<std::vector<std::pair<int, int>>> lanes;
    for (Jump &j : jumps) {
        const int lo = std::min(j.from, j.to), hi = std::max(j.from, j.to);
        size_t k = 0;
        while (k < lanes.size() && std::any_of(lanes[k].begin(), lanes[k].end(), [&](const std::pair<int, int> &r) {
                   return r.first <= hi && lo <= r.second;
               }))
            ++k;
        if (k == lanes.size()) lanes.emplace_back();
        lanes[k].push_back({lo, hi});
        j.lane = static_cast<int>(k);
    }
    const float gutter = std::clamp(static_cast<float>(lanes.size()) * 6.0f + 12.0f, 16.0f, 96.0f) * scale_;

    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    // Up and Down: the step before or after (Shift: the run picked grows).
    {
        const auto row = row_of.find(hot_step_);
        if (const int to = list_key(row == row_of.end() ? -1 : row->second, static_cast<int>(steps.size())); to >= 0) {
            const u32 at = steps[static_cast<size_t>(to)].at;
            if (ImGui::GetIO().KeyShift && row_of.count(step_anchor_)) {
                const int from = row_of[step_anchor_];
                step_sel_.clear();
                for (int r = std::min(from, to); r <= std::max(from, to); ++r) step_sel_.push_back(steps[static_cast<size_t>(r)].at);
            } else {
                step_sel_.assign(1, at);
                step_anchor_ = at;
            }
            hot_step_ = at;
            scroll_to_step_ = true;
        }
    }
    // The Step column has room for an enemy's words at least: in a pane too
    // narrow for that the table is wider than the pane, and scrolls sideways.
    const float step_min = ImGui::CalcTextSize("enemy 00000").x + 2 * ImGui::GetStyle().CellPadding.x;
    const float pane_w = ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize;
    const float wide = steps_fixed_w_ > 0 && pane_w < steps_fixed_w_ + step_min ? steps_fixed_w_ + step_min : 0;
    if (!ImGui::BeginTable("steps", 10, flags | (wide > 0 ? ImGuiTableFlags_ScrollX : 0), ImVec2(0, 0), wide)) {
        if (edit) change_script(scene, *edit);
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("#");
    ImGui::TableSetupColumn("##jumps", ImGuiTableColumnFlags_WidthFixed, gutter);
    ImGui::TableSetupColumn("Shown");
    ImGui::TableSetupColumn("At");
    ImGui::TableSetupColumn("Time");
    ImGui::TableSetupColumn("Step", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 44 * scale_);
    ImGui::TableSetupColumn("Then wait", ImGuiTableColumnFlags_WidthFixed, 64 * scale_);
    ImGui::TableSetupColumn("X", ImGuiTableColumnFlags_WidthFixed, 52 * scale_);
    ImGui::TableSetupColumn("Y", ImGuiTableColumnFlags_WidthFixed, 52 * scale_);
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    // Where each column begins and the table ends, for a step's words that
    // go on over the empty columns after them.
    float col_x[10] = {}, table_right = 0;
    const float table_clip_right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() -
                                   (ImGui::GetScrollMaxY() > 0 ? ImGui::GetStyle().ScrollbarSize : 0);
    for (int c = 0; c < 10; ++c) {
        ImGui::TableSetColumnIndex(c);
        col_x[c] = ImGui::GetCursorScreenPos().x;
        if (c == 9) table_right = col_x[c] + ImGui::GetContentRegionAvail().x;
        ImGui::TableHeader(ImGui::TableGetColumnName(c));
        if (c == 2) item_tooltip("Clear it to hide the enemy: the game waits as it would, and sends it in no more.");
        if (c == 3) item_tooltip("Where the step is in the program ROM: its place in the script, not a time.");
        if (c == 4)
            item_tooltip("When it ran as the timeline played the scene (the first time), from the scene's start. "
                                  "Click it to go there. -: it didn't run (its condition went the other way, or the "
                                  "timeline stops before it).");
        if (c == 7)
            item_tooltip("Frames from this enemy to the next step: to make an enemy come sooner, lower the wait "
                                  "of the step before it.");
    }
    // What the other columns take, for the next frame's table.
    steps_fixed_w_ = table_right - col_x[0] + 2 * ImGui::GetStyle().CellPadding.x - (col_x[6] - col_x[5]);
    const bool flash = SDL_GetTicks() < flash_until_;
    std::vector<float> row_y(steps.size());  // each row's middle, on screen
    float gutter_x = 0;
    for (size_t i = 0; i < steps.size(); ++i) {
        const SpawnStep &st = steps[i];
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(st.at));
        const bool next = g.scene == scene && g.script == st.at;
        if (next) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(60, 90, 40, 255));
        if (flash && flash_at_ == st.at) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(120, 100, 30, 255));
        if (st.hidden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TableNextColumn();
        row_y[i] = ImGui::GetCursorScreenPos().y + ImGui::GetFrameHeight() / 2;
        ImGui::AlignTextToFramePadding();
        // Its handle: dragged, the step, or the steps picked with it, go to
        // another place. Before the row's Selectable, so it's the one under
        // the mouse; a click on the row picks, and moves nothing.
        ImGui::InvisibleButton("##grip", ImVec2(12 * scale_, ImGui::GetFrameHeight()));
        draw_grip(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::IsItemHovered() || ImGui::IsItemActive(), scale_);
        if (!ImGui::IsItemActive()) item_tooltip("Drag to move it (with the steps picked, if it's one of them).");
        if (ImGui::BeginDragDropSource()) {
            drag_steps_ = in_sel(st.at) && sel_rows.size() > 1 ? sel_rows : std::vector<u32>{st.at};
            ImGui::SetDragDropPayload("TAD_STEPS", &scene, sizeof scene);
            if (drag_steps_.size() > 1) ImGui::Text("%zu steps", drag_steps_.size());
            else ImGui::Text("step %zu: %s", i + 1, st.text.c_str());
            ImGui::EndDragDropSource();
        }
        ImGui::SameLine(0, 2 * scale_);
        char index[24];
        std::snprintf(index, sizeof index, "%zu", i + 1);
        if (ImGui::Selectable(index, hot_step_ == st.at || in_sel(st.at),
                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
            const ImGuiIO &io = ImGui::GetIO();
            if (io.KeyShift && row_of.count(step_anchor_)) {
                // A run from the last step clicked.
                const int from = row_of[step_anchor_], to = static_cast<int>(i);
                step_sel_.clear();
                for (int r = std::min(from, to); r <= std::max(from, to); ++r) step_sel_.push_back(steps[static_cast<size_t>(r)].at);
                hot_step_ = st.at;
            } else if (io.KeyCtrl) {
                if (in_sel(st.at)) std::erase(step_sel_, st.at);
                else step_sel_.push_back(st.at);
                hot_step_ = in_sel(st.at) ? st.at : (step_sel_.empty() ? 0 : step_sel_.back());
                step_anchor_ = st.at;
            } else {
                const bool on = !(hot_step_ == st.at && step_sel_.size() <= 1);
                pick_spawn(on ? st.at : 0, true);
                // Its sprites, in the sprite editor: what it is.
                if (on && st.kind == K::Spawn) open_spawn_sprites(scene, st);
                // Game: the frame it ran at (unless Game is locked).
                if (const auto r = ran_at.find(st.at); on && r != ran_at.end()) list_go(r->second);
            }
        }
        // Dropped on a step, the steps dragged by their handles, or a new one
        // from the step library: before it, or after it in its lower half.
        if (ImGui::BeginDragDropTarget()) {
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const bool lower = ImGui::GetIO().MousePos.y > (a.y + b.y) / 2;
            const size_t before = i + (lower ? 1 : 0);
            const ImGuiDragDropFlags f = ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
            const ImGuiPayload *moved = ImGui::AcceptDragDropPayload("TAD_STEPS", f);
            const ImGuiPayload *added = moved ? nullptr : ImGui::AcceptDragDropPayload("TAD_NEW_STEP", f);
            if (moved || added) {
                const float y = lower ? b.y : a.y;
                const ImVec2 table_min = ImGui::GetWindowPos();
                ImGui::GetForegroundDrawList()->AddLine(ImVec2(table_min.x, y), ImVec2(table_min.x + ImGui::GetWindowWidth(), y),
                                                        IM_COL32(255, 210, 60, 255), 2.5f * scale_);
            }
            if (moved && moved->IsDelivery() && *static_cast<const int *>(moved->Data) == scene)
                if (ScriptEdit e = laid_out(steps, drag_steps_, {}, before); !same_order(steps, e)) edit = std::move(e);
            if (added && added->IsDelivery()) {
                const NewStepPayload &n = *static_cast<const NewStepPayload *>(added->Data);
                edit = laid_out(steps, {}, {ScriptItem{0, std::vector<u8>(n.bytes, n.bytes + n.size), 0}}, before);
            }
            ImGui::EndDragDropTarget();
        }
        // Right-click: what to do with it (with the others picked, if it's
        // one of them).
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !in_sel(st.at)) pick_spawn(st.at, true);
        if (ImGui::BeginPopupContextItem("step menu")) {
            const std::vector<u32> them = picked.size() > 1 && in_sel(st.at) ? picked
                                          : st.kind == K::Spawn             ? std::vector<u32>{st.at}
                                                                            : std::vector<u32>{};
            const bool any_shown = std::any_of(them.begin(), them.end(), [&](u32 a) { return !steps[static_cast<size_t>(row_of[a])].hidden; });
            const bool any_hidden = std::any_of(them.begin(), them.end(), [&](u32 a) { return steps[static_cast<size_t>(row_of[a])].hidden; });
            const std::string what = them.size() > 1 ? " the " + std::to_string(them.size()) + " picked" : "";
            if (ImGui::MenuItem(("Hide" + what).c_str(), nullptr, false, any_shown)) edit = ScriptEdit{them, {}, {}};
            if (ImGui::MenuItem(("Show" + what).c_str(), nullptr, false, any_hidden)) edit = ScriptEdit{{}, them, {}};
            if (ImGui::MenuItem(("Copy" + what).c_str(), nullptr, false, !them.empty())) edit = ScriptEdit{{}, {}, them};
            {
                // Every enemy shown but these.
                std::vector<u32> rest;
                for (const SpawnStep &o : steps)
                    if (o.kind == K::Spawn && !o.hidden && std::find(them.begin(), them.end(), o.at) == them.end()) rest.push_back(o.at);
                if (ImGui::MenuItem("Hide others", nullptr, false, !them.empty() && !rest.empty())) edit = ScriptEdit{rest, {}, {}};
            }
            if (here && st.at != g.script) {
                ImGui::Separator();
                if (ImGui::MenuItem("Play to here")) run_to(st.at);
            }
            if (st.target) {
                ImGui::Separator();
                char go[40];
                std::snprintf(go, sizeof go, "Show where it goes (%05x)", st.target);
                if (ImGui::MenuItem(go)) {
                    scroll_at_ = flash_at_ = st.target;
                    flash_until_ = SDL_GetTicks() + 1200;
                }
            }
            ImGui::EndPopup();
        }
        if (scroll_to_step_ && hot_step_ == st.at) {
            ImGui::SetScrollHereY(0.5f);
            scroll_to_step_ = false;
        }
        if (scroll_at_ == st.at) {
            ImGui::SetScrollHereY(0.3f);
            scroll_at_ = 0;
        }
        if (next) item_tooltip("the step the game runs next, in %d frames", g.script_wait);
        ImGui::TableNextColumn();  // the jumps, drawn below
        gutter_x = ImGui::GetCursorScreenPos().x;
        ImGui::TableNextColumn();
        if (st.kind == K::Spawn) {
            bool shown = !st.hidden;
            if (ImGui::Checkbox("##shown", &shown)) {
                const std::vector<u32> them = picked.size() > 1 && in_sel(st.at) ? picked : std::vector<u32>{st.at};
                edit = shown ? ScriptEdit{{}, them, {}} : ScriptEdit{them, {}, {}};
            }
        }
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%05x", st.at);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        if (const auto r = ran_at.find(st.at); r != ran_at.end()) {
            const std::string when = frame_time(r->second - scene_from, hz);
            if (ImGui::TextLink(when.c_str())) {
                paused_ = true;
                go_to(r->second + 1);
                tl_show_now_ = true;
            }
            item_tooltip("It ran at frame %d of the timeline, %s after the scene began (frame %d). Click: go there.",
                                  r->second, when.c_str(), scene_from);
        } else {
            ImGui::TextDisabled("-");
        }
        ImGui::TableNextColumn();
        // The step in words. An enemy's has its own column's room; another
        // step's goes on over the columns after it that it leaves empty. What
        // doesn't fit goes on to a line more.
        const float step_x = ImGui::GetCursorScreenPos().x, pad = ImGui::GetStyle().CellPadding.x;
        float step_right = step_x + ImGui::GetContentRegionAvail().x;
        bool spill = false;
        if (st.kind != K::Spawn) {
            // (As far as the table shows, where it is scrolled sideways.)
            const float to = std::min(st.type ? col_x[6] : st.wait ? col_x[7] : st.x ? col_x[8] : st.y ? col_x[9] : table_right,
                                      table_clip_right) - pad;
            spill = to > step_right;
            if (spill) {
                step_right = to;
                const ImVec2 lo = ImGui::GetWindowDrawList()->GetClipRectMin(), hi = ImGui::GetWindowDrawList()->GetClipRectMax();
                ImGui::PushClipRect(lo, ImVec2(std::min(std::max(hi.x, to), table_clip_right), hi.y), false);
            }
        }
        CellFlow flow(step_right);
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        if (st.kind == K::Spawn) {
            char full[48], brief[24];
            std::snprintf(full, sizeof full, "enemy, its moves at %05x", st.moves);
            std::snprintf(brief, sizeof brief, "enemy %05x", st.moves);
            const bool roomy = ImGui::CalcTextSize(full).x <= step_right - step_x;
            flow.text(roomy ? full : brief);
            if (!roomy) item_tooltip("An enemy: its moves are at %05x.", st.moves);
            if (st.shared > 1) {
                char times[16];
                std::snprintf(times, sizeof times, "(x%d)", st.shared);
                flow.text(times, nullptr, spacing, true);
                item_tooltip("%d enemies of the scene start with these moves: they all come in where X and Y say.", st.shared);
            }
            if (st.hidden) flow.text("hidden", nullptr, spacing, true);
        } else {
            // The object it looks at: a link to it in the Objects tab.
            u32 record = 0;
            for (const SceneObject &so : sc.objects)
                if (st.object && so.slot == st.object) record = so.record;
            char hex[8];
            std::snprintf(hex, sizeof hex, "%05x", record);
            const size_t cut = record ? st.text.find(hex) : std::string::npos;
            // Its number, to change, where the text says it.
            const bool in_hex = st.text.find('&') != std::string::npos;
            char num[8];
            std::snprintf(num, sizeof num, in_hex ? "%02x" : "%d", st.value.value);
            const size_t value_at = st.value ? st.text.find(num) : std::string::npos;
            const char *const text = st.text.c_str();
            if (cut == std::string::npos && value_at != std::string::npos) {
                flow.text(text, text + value_at);
                flow.next(40 * scale_, 3 * scale_);
                int v = 0;
                if (rom_input("##value", st.value, 0, &v, in_hex, 40 * scale_)) set_rom(st.value, v, scene);
                item_tooltip("Its number: drag it, or click and type (written in place).");
                flow.text(text + value_at + std::strlen(num), nullptr, 3 * scale_);
            } else if (cut == std::string::npos) {
                flow.text(text);
                if (st.object) item_tooltip("The game keeps that object at %05x.", st.object);
            } else {
                flow.text(text, text + cut);
                flow.next(ImGui::CalcTextSize(hex).x, 0);
                if (ImGui::TextLink(hex)) {
                    hot_object_ = record;
                    scenes_tab_ = 2;
                    scroll_to_object_ = true;
                }
                item_tooltip("Show the object (the game keeps it at %05x)", st.object);
                flow.text(text + cut + 5);
            }
            if (st.target) {
                // Where it goes: a click shows that step.
                char to[16];
                std::snprintf(to, sizeof to, "%05x", st.target);
                flow.next(ImGui::CalcTextSize(to).x, 4 * scale_);
                const bool go = ImGui::TextLink(to);
                item_tooltip("Show that step");
                if (go) {
                    scroll_at_ = flash_at_ = st.target;
                    flash_until_ = SDL_GetTicks() + 1200;
                }
                // ... or another.
                if (st.jump) {
                    flow.next(ImGui::GetFrameHeight(), 2 * scale_);
                    if (ImGui::BeginCombo("##goes", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_HeightLarge)) {
                        for (size_t k = 0; k < steps.size(); ++k) {
                            char label[160];
                            std::snprintf(label, sizeof label, "%zu  %05x  %s", k + 1, steps[k].at, steps[k].text.c_str());
                            if (ImGui::Selectable(label, steps[k].at == st.target))
                                set_rom(st.jump, static_cast<int>(steps[k].at), scene);
                        }
                        ImGui::EndCombo();
                    }
                    item_tooltip("Where it goes: pick another step (written in place).");
                }
            }
            // What it tests, as the game has it now, to change (the scene
            // on screen).
            if (here && !st.reads.empty()) {
                flow.line();
                flow.text("now", nullptr, 0, true);
                const float ram_w = ImGui::CalcTextSize("000").x + ImGui::GetStyle().FramePadding.x * 2;
                for (u32 a : st.reads) {
                    flow.next(ram_w, spacing);
                    char about[96] = "";
                    if (st.object && a == st.object + 1)
                        std::snprintf(about, sizeof about, "object %05x's flags: bit 2 broken, bit 1 done", record ? record : st.object);
                    ram_input(a, names, about[0] ? about : nullptr);
                }
                if (const RamName *n = st.reads.size() == 1 || st.object ? ram_name_of(names, st.reads[0]) : nullptr)
                    flow.text(st.object ? "the object's flags" : n->name, nullptr, spacing, true);
                else if (st.object)
                    flow.text("the object's flags", nullptr, spacing, true);
            }
        }
        if (spill) ImGui::PopClipRect();
        ImGui::TableNextColumn();
        if (st.type) {
            char cur[8];
            std::snprintf(cur, sizeof cur, "%02x", st.type.value);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (st.alike.size() > 1 && ImGui::BeginCombo("##type", cur)) {
                for (int t : st.alike) {
                    char name[8];
                    std::snprintf(name, sizeof name, "%02x", t);
                    if (ImGui::Selectable(name, t == st.type.value)) set_rom(st.type, t, scene, spawn_read_at(scene, st, false));
                    enemy_tooltip(t, nullptr);
                }
                ImGui::EndCombo();
            } else if (st.alike.size() <= 1) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(cur);
            }
            enemy_tooltip(static_cast<int>(st.type.value), st.alike.size() > 1 ? "The enemy's type. It can become one the game moves with the same code: pick it here."
                                                                               : "The enemy's type. The game moves no other type with the same code.");
        }
        int v = 0;
        ImGui::TableNextColumn();
        if (st.kind == K::Spawn && !st.wait) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("0");
            item_tooltip("The next step comes at once (show it to wait more).");
        } else if (rom_input("##wait", st.wait, 0, &v)) {
            set_rom(st.wait, std::max(v, 1), scene, spawn_read_at(scene, st, false));
        }
        ImGui::TableNextColumn();
        if (rom_input("##x", st.x, 0, &v)) set_rom(st.x, v, scene, spawn_read_at(scene, st, true));
        ImGui::TableNextColumn();
        if (rom_input("##y", st.y, st.screen_dy, &v)) set_rom(st.y, v, scene, spawn_read_at(scene, st, true));
        if (st.hidden) ImGui::PopStyleColor();
        ImGui::PopID();
    }
    // The jumps, in the gutter: from the step to where it goes, an arrow
    // into that step; brighter for the step picked or under the mouse.
    if (!jumps.empty() && ImGui::TableSetColumnIndex(1)) {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const float h = ImGui::GetFrameHeight();
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        int under = -1;
        if (ImGui::IsWindowHovered())
            for (size_t i = 0; i < row_y.size(); ++i)
                if (std::fabs(mouse.y - row_y[i]) <= h / 2 + 1) under = static_cast<int>(i);
        const float right = gutter_x + gutter - 3 * scale_;
        const float step = std::min(6.0f * scale_, (gutter - 12 * scale_) / static_cast<float>(std::max<size_t>(lanes.size(), 1)));
        for (int pass = 0; pass < 2; ++pass)
            for (const Jump &j : jumps) {
                const bool hot = steps[static_cast<size_t>(j.from)].at == hot_step_ || steps[static_cast<size_t>(j.to)].at == hot_step_ ||
                                 j.from == under || j.to == under;
                if (hot != (pass == 1)) continue;  // the bright ones on top
                const ImU32 col = j.always ? IM_COL32(110, 160, 255, hot ? 255 : 150) : IM_COL32(110, 210, 110, hot ? 255 : 150);
                const float t = (hot ? 2.2f : 1.2f) * scale_;
                const float x = right - 6 * scale_ - static_cast<float>(j.lane) * step;
                const float y1 = row_y[static_cast<size_t>(j.from)], y2 = row_y[static_cast<size_t>(j.to)];
                dl->AddCircleFilled(ImVec2(right - 2 * scale_, y1), 1.8f * scale_, col);
                dl->AddLine(ImVec2(right - 2 * scale_, y1), ImVec2(x, y1), col, t);
                dl->AddLine(ImVec2(x, y1), ImVec2(x, y2), col, t);
                dl->AddLine(ImVec2(x, y2), ImVec2(right - 4 * scale_, y2), col, t);
                dl->AddTriangleFilled(ImVec2(right + 1 * scale_, y2), ImVec2(right - 5 * scale_, y2 - 3.5f * scale_),
                                      ImVec2(right - 5 * scale_, y2 + 3.5f * scale_), col);
            }
    }
    ImGui::EndTable();
    if (edit) change_script(scene, *edit);
}

// What the scenes' enemy scripts are made of, to drag into the Enemies
// tab: every enemy of every scene (its type and moves: where it comes in
// and how it goes), a wait, each kind of If, go to and stop.
void App::library_window() {
    if (focus_library_) {
        ImGui::SetNextWindowFocus();
        focus_library_ = false;
    }
    // Where the layout doesn't have it yet: with the Enemy window.
    if (const ImGuiWindow *w = ImGui::FindWindowByName("Enemy"); w && w->DockId)
        ImGui::SetNextWindowDockID(w->DockId, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380 * scale_, 480 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Step library", &show_library_)) {
        ImGui::End();
        return;
    }
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    const std::span<const u8> rom = doc_.region("maincpu");
    ImGui::TextWrapped("What the scenes' enemy scripts are made of. Drag one into the Enemies tab (Scenes window) to "
                       "put it there, or double-click it to put it after the step picked. A new If or go to goes on "
                       "to the step after it: pick where it goes on its row.");
    int id = 0;
    const auto item = [&](const std::string &label, std::vector<u8> bytes, const char *tip, int enemy_type = -1) {
        ImGui::PushID(id++);
        // Room on the left for its handle: the whole row drags, as it does.
        const float grip_w = 12 * scale_;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Selectable(("##" + label).c_str(), false, ImGuiSelectableFlags_AllowDoubleClick,
                          ImVec2(grip_w + 2 * scale_ + ImGui::CalcTextSize(label.c_str()).x, 0));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        const ImVec2 b = ImGui::GetItemRectMax();
        draw_grip(at, ImVec2(at.x + grip_w, b.y), hot, scale_);
        ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + grip_w + 2 * scale_, at.y), ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
        if (enemy_type >= 0) enemy_tooltip(enemy_type, tip);
        else if (tip) item_tooltip("%s", tip);
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            library_insert_ = ScriptItem{0, bytes, 0};
        if (ImGui::BeginDragDropSource()) {
            NewStepPayload n;
            n.size = static_cast<u8>(std::min<size_t>(bytes.size(), sizeof n.bytes));
            std::copy(bytes.begin(), bytes.begin() + n.size, n.bytes);
            ImGui::SetDragDropPayload("TAD_NEW_STEP", &n, sizeof n);
            ImGui::TextUnformatted(label.c_str());
            ImGui::EndDragDropSource();
        }
        ImGui::PopID();
    };
    const auto with_long = [](std::vector<u8> v, u32 l) {
        for (int sh = 24; sh >= 0; sh -= 8) v.push_back(static_cast<u8>(l >> sh));
        return v;
    };

    if (ImGui::CollapsingHeader("Waits and flow", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SetNextItemWidth(90 * scale_);
        ImGui::DragInt("frames", &library_wait_, 0.5f, 1, 255);
        ImGui::SameLine();
        item("wait " + std::to_string(library_wait_) + " frames", {0xf1, static_cast<u8>(library_wait_)},
             "The script waits this many frames before its next step.");
        item("go to", with_long({0xf0, 0xff}, 0), "On to another step: pick which on its row.");
        item("stop", {0x00, 0x00}, "The script ends: no more enemies come in.");
    }
    if (ImGui::CollapsingHeader("Conditions", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Their numbers as the game uses them first (else as below).
        std::map<u8, u8> used;
        for (const SceneInfo &sc : scenes)
            for (const SpawnStep &st : sc.steps)
                if (st.kind == SpawnStep::Kind::If && st.at < rom.size() && st.value) used.emplace(rom[st.at], static_cast<u8>(st.value.value));
        const auto n_of = [&](u8 op, u8 fallback) { return used.count(op) ? used[op] : fallback; };
        const struct {
            u8 op, n;
            const char *text, *tip;
        } kinds[] = {
            {0xf4, n_of(0xf4, 4), "if the rank is under %d, go to", "The rank grows as the game goes on (and with the difficulty)."},
            {0xf5, 0, "unless two play, go to", "Two players: on to the next step; one: it goes."},
            {0xf6, n_of(0xf6, 5), "if more than %d enemies are left, go to", "The enemies of the scene's gauge left to beat."},
            {0xf7, n_of(0xf7, 0), "if the players have more than %d dynamite, go to", "Their dynamite, together."},
            {0xf8, n_of(0xf8, 0), "at random (bit %d of the random byte), go to", "Half the time, as the game's random byte goes."},
            {0xf9, n_of(0xf9, 0x40), "if the frame count & %02x, go to", "As the frames go: a bit of the frame count."},
        };
        for (const auto &k : kinds) {
            char label[96];
            std::snprintf(label, sizeof label, k.text, k.n);
            item(label, with_long({k.op, k.n}, 0), k.tip);
        }
        // The objects of the scene the Enemies tab shows.
        if (enemies_scene_ >= 0 && enemies_scene_ < static_cast<int>(scenes.size()))
            for (const SceneObject &o : scenes[static_cast<size_t>(enemies_scene_)].objects) {
                if (!o.slot) continue;
                char label[96];
                std::snprintf(label, sizeof label, "if object %05x broke, go to", o.record);
                item(label, with_long(with_long({0xf2, 0}, o.slot + 1), 0), "An object of this scene: when it's shot to pieces.");
                std::snprintf(label, sizeof label, "if object %05x's bit 1 is clear, go to", o.record);
                item(label, with_long(with_long({0xf3, 0}, o.slot + 1), 0), "An object of this scene: until it's done.");
            }
    }
    // The enemies: by type, then by their moves (where they come in, how
    // they go); those of the scene the Enemies tab shows first.
    struct Kind {
        int wait = 0, x = 0, y = 0;
        bool at = false;
        std::string scenes;
    };
    std::map<int, std::map<u32, Kind>> types;
    for (const SceneInfo &sc : scenes)
        for (const SpawnStep &st : sc.steps) {
            if (st.kind != SpawnStep::Kind::Spawn) continue;
            Kind &k = types[st.type.value][st.moves];
            if (k.scenes.empty()) {
                k.wait = st.wait.value;
                k.at = st.x && st.y;
                k.x = st.x.value;
                k.y = st.y.value + st.screen_dy;
            }
            if (k.scenes.find(sc.name) == std::string::npos) k.scenes += (k.scenes.empty() ? "" : " ") + sc.name;
        }
    const auto enemy = [&](int type, u32 moves, const Kind &k, bool where) {
        char label[160];
        const std::string in = where ? "  (" + k.scenes + ")" : "";
        if (k.at) std::snprintf(label, sizeof label, "enemy %02x at %d,%d, then %d frames%s", type, k.x, k.y, k.wait, in.c_str());
        else std::snprintf(label, sizeof label, "enemy %02x, moves %05x, then %d frames%s", type, moves, k.wait, in.c_str());
        item(label, with_long({static_cast<u8>(type), static_cast<u8>(k.wait)}, moves),
             "An enemy of this type with these moves (where it comes in, and how it goes), as in the scenes after it.", type);
    };
    if (enemies_scene_ >= 0 && enemies_scene_ < static_cast<int>(scenes.size())) {
        const SceneInfo &sc = scenes[static_cast<size_t>(enemies_scene_)];
        if (ImGui::CollapsingHeader(("Enemies of " + sc.name + "###scene enemies").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            std::set<std::pair<int, u32>> seen;
            for (const SpawnStep &st : sc.steps)
                if (st.kind == SpawnStep::Kind::Spawn && seen.insert({st.type.value, st.moves}).second)
                    enemy(st.type.value, st.moves, types[st.type.value][st.moves], false);
        }
    }
    if (ImGui::CollapsingHeader("Enemies of every scene")) {
        for (const auto &[type, kinds] : types) {
            char head[48];
            std::snprintf(head, sizeof head, "enemy %02x (%zu)", type, kinds.size());
            const bool open = ImGui::TreeNode(head);
            enemy_tooltip(type, nullptr);
            if (!open) continue;
            for (const auto &[moves, k] : kinds) enemy(type, moves, k, true);
            ImGui::TreePop();
        }
    }
    ImGui::End();
}

// Hides, shows or copies spawns (Inspect::edit_script()): the script goes
// into the program ROM's free space, which is where the dump has the 0xff
// bytes it ends with; the picks follow the steps there.
void App::change_script(int scene, const ScriptEdit &edit) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().edit_script(scene, edit, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    const auto moved = [&](u32 a) {
        for (const auto &[from, to] : out.moved)
            if (from == a) return to;
        return a;
    };
    if (!out.added.empty()) {
        step_sel_ = out.added;
        hot_step_ = out.added.front();
    } else if (!out.copies.empty()) {
        step_sel_ = out.copies;
        hot_step_ = out.copies.front();
    } else {
        for (u32 &a : step_sel_) a = moved(a);
        hot_step_ = moved(hot_step_);
    }
    step_anchor_ = moved(step_anchor_);
    if (!out.moved.empty()) {
        steps_moved(out.moved, false);
        step_moves_[doc_.undo_step()] = out.moved;
    }
    flash_at_ = scroll_at_ = hot_step_;
    flash_until_ = SDL_GetTicks() + 1200;
    if (doc_.take_bytes_changed()) {
        rom_changed(first_frame_of(scene, scene));
        traced_.stale = true;
    }
}

// What a scene puts on screen as it begins: its box (centre and half size,
// on the picture) and how many hits it takes.
void App::objects_tab(const std::vector<SceneInfo> &scenes, int scene) {
    if (scene < 0) {
        ImGui::TextDisabled("No scene on screen: pick one in the Scenes tab.");
        return;
    }
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    if (sc.objects.empty()) {
        ImGui::TextDisabled("Its setup routine lists no objects.");
        return;
    }
    ImGui::TextWrapped("What the scene's setup routine (%05x) puts on screen: boxes on the picture (centre, half "
                       "width and height) and the hits they take. Drag a number, or click it and type. Edits change "
                       "the program ROM in place (PCB-compatible) and show when the scene begins again.", sc.setup);
    const auto in_sel = [&](u32 r) { return std::find(object_sel_.begin(), object_sel_.end(), r) != object_sel_.end(); };
    // The objects picked, and what to do with them, once the table is drawn.
    std::vector<u32> picked, shown_all, hidden_all, others;
    for (const SceneObject &o : sc.objects) {
        if (in_sel(o.record)) picked.push_back(o.record);
        (o.hidden ? hidden_all : shown_all).push_back(o.record);
        if (!o.hidden && !in_sel(o.record)) others.push_back(o.record);
    }
    std::optional<std::pair<std::vector<u32>, std::vector<u32>>> change;  // hide, show
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::Button("Hide")) change = {{picked, {}}};
    item_tooltip("The setup leaves them out: not drawn, nothing to shoot (a tile object's tiles stay in the map).");
    ImGui::SameLine();
    if (ImGui::Button("Show")) change = {{{}, picked}};
    ImGui::EndDisabled();
    ImGui::SameLine(0, 14 * scale_);
    ImGui::BeginDisabled(shown_all.empty());
    if (ImGui::Button("Hide all")) change = {{shown_all, {}}};
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(hidden_all.empty());
    if (ImGui::Button("Show all")) change = {{{}, hidden_all}};
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(picked.empty() || others.empty());
    if (ImGui::Button("Hide others")) change = {{others, {}}};
    ImGui::EndDisabled();
    item_tooltip("Every object of the scene but those picked.");
    ImGui::SameLine();
    if (picked.empty()) ImGui::TextDisabled("Pick objects (Ctrl+click, Shift+click) to hide or show them.");
    else ImGui::TextDisabled("%zu picked", picked.size());
    item_tooltip("The setup's call that puts them in goes through a few instructions in the program ROM's free "
                          "space, which leave a hidden one's slot empty: it runs on the PCB too. One undo step.");

    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    // Up and Down: the object before or after (Shift: the run picked grows).
    {
        const auto row_of_object = [&](u32 record) {
            for (size_t r = 0; r < sc.objects.size(); ++r)
                if (sc.objects[r].record == record) return static_cast<int>(r);
            return -1;
        };
        if (const int to = list_key(row_of_object(hot_object_), static_cast<int>(sc.objects.size())); to >= 0) {
            const u32 record = sc.objects[static_cast<size_t>(to)].record;
            if (const int from = row_of_object(object_anchor_); ImGui::GetIO().KeyShift && from >= 0) {
                object_sel_.clear();
                for (int r = std::min(from, to); r <= std::max(from, to); ++r) object_sel_.push_back(sc.objects[static_cast<size_t>(r)].record);
            } else {
                object_sel_.assign(1, record);
                object_anchor_ = record;
            }
            hot_object_ = record;
            scroll_to_object_ = true;
        }
    }
    // The object picked: under the table, what it left as it was shot to
    // pieces (traced, as for the Enemy window).
    const SceneObject *hot = nullptr;
    for (const SceneObject &o : sc.objects)
        if (o.record == hot_object_ && !o.hidden) hot = &o;
    if (hot && traced_.scene != scene) trace_scene(scene);
    // With one picked: down to what is shown of it under the list.
    const float list_h = std::max(ImGui::GetFrameHeightWithSpacing() * 6, ImGui::GetContentRegionAvail().y - objects_below_);
    if (!ImGui::BeginTable("objects", 9, flags, ImVec2(0, hot ? list_h : 0))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("#");
    ImGui::TableSetupColumn("Shown");
    ImGui::TableSetupColumn("Record");
    ImGui::TableSetupColumn("Type");
    for (const char *c : {"Hits", "X", "Y", "Half W", "Half H"})
        ImGui::TableSetupColumn(c, ImGuiTableColumnFlags_WidthFixed, 52 * scale_);
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < sc.objects.size(); ++i) {
        const SceneObject &o = sc.objects[i];
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(o.record));
        if (o.hidden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        char index[24];
        std::snprintf(index, sizeof index, "%zu", i + 1);
        if (ImGui::Selectable(index, hot_object_ == o.record || in_sel(o.record),
                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
            const ImGuiIO &io = ImGui::GetIO();
            const auto anchor = std::find_if(sc.objects.begin(), sc.objects.end(),
                                             [&](const SceneObject &x) { return x.record == object_anchor_; });
            if (io.KeyShift && anchor != sc.objects.end()) {
                // A run from the last one clicked.
                const size_t from = static_cast<size_t>(anchor - sc.objects.begin());
                object_sel_.clear();
                for (size_t r = std::min(from, i); r <= std::max(from, i); ++r) object_sel_.push_back(sc.objects[r].record);
                hot_object_ = o.record;
            } else if (io.KeyCtrl) {
                if (in_sel(o.record)) std::erase(object_sel_, o.record);
                else object_sel_.push_back(o.record);
                hot_object_ = in_sel(o.record) ? o.record : (object_sel_.empty() ? 0 : object_sel_.back());
                object_anchor_ = o.record;
            } else {
                const bool off = hot_object_ == o.record && object_sel_.size() <= 1;
                hot_object_ = off ? 0 : o.record;
                object_sel_.clear();
                if (!off) object_sel_.push_back(o.record);
                object_anchor_ = o.record;
            }
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !in_sel(o.record)) {
            hot_object_ = o.record;
            object_sel_.assign(1, o.record);
            object_anchor_ = o.record;
        }
        if (ImGui::BeginPopupContextItem("object menu")) {
            const std::vector<u32> them = picked.size() > 1 && in_sel(o.record) ? picked : std::vector<u32>{o.record};
            const std::string what = them.size() > 1 ? " the " + std::to_string(them.size()) + " picked" : "";
            std::vector<u32> rest;
            for (const SceneObject &x : sc.objects)
                if (!x.hidden && std::find(them.begin(), them.end(), x.record) == them.end()) rest.push_back(x.record);
            if (ImGui::MenuItem(("Hide" + what).c_str())) change = {{them, {}}};
            if (ImGui::MenuItem(("Show" + what).c_str())) change = {{{}, them}};
            if (ImGui::MenuItem("Hide others", nullptr, false, !rest.empty())) change = {{rest, {}}};
            ImGui::EndPopup();
        }
        if (scroll_to_object_ && hot_object_ == o.record) {
            ImGui::SetScrollHereY(0.5f);
            scroll_to_object_ = false;
        }
        ImGui::TableNextColumn();
        bool shown = !o.hidden;
        if (ImGui::Checkbox("##shown", &shown)) {
            const std::vector<u32> them = picked.size() > 1 && in_sel(o.record) ? picked : std::vector<u32>{o.record};
            change = shown ? std::pair<std::vector<u32>, std::vector<u32>>{{}, them}
                           : std::pair<std::vector<u32>, std::vector<u32>>{them, {}};
        }
        item_tooltip("Clear it to hide the object: the setup leaves it out.");
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%05x", o.record);
        item_tooltip("its record in the program ROM; the game keeps it at %05x", o.slot);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%02x", o.type);
        int v = 0;
        ImGui::TableNextColumn();
        if (o.hp) {
            if (rom_input("##hp", o.hp, 0, &v)) set_rom(o.hp, std::max(v, 1), scene);
        } else {
            ImGui::TextDisabled("-");
        }
        ImGui::TableNextColumn();
        if (rom_input("##x", o.x, 0, &v)) set_rom(o.x, v, scene);
        ImGui::TableNextColumn();
        if (rom_input("##y", o.y, o.screen_dy, &v)) set_rom(o.y, v, scene);
        ImGui::TableNextColumn();
        if (rom_input("##w", o.half_w, 0, &v)) set_rom(o.half_w, std::max(v, 0), scene);
        ImGui::TableNextColumn();
        if (rom_input("##h", o.half_h, 0, &v)) set_rom(o.half_h, std::max(v, 0), scene);
        if (o.hidden) ImGui::PopStyleColor();
        ImGui::PopID();
    }
    ImGui::EndTable();
    const Below below{objects_below_};
    if (hot) object_left(*hot, scene);
    if (change) hide_objects(scene, change->first, change->second);
}

// What a scene object gives as it's shot, as its record and its hit script
// have it (to edit), then what it left as it was shot to pieces
// (left_tab()), and the points it gave, as the trace of its scene saw them.
void App::object_left(const SceneObject &o, int scene) {
    ImGui::SeparatorText("When it's shot");
    if (o.points) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Points when shot to pieces");
        ImGui::SameLine();
        int v = 0;
        if (field_input("##points", o.points, SlotField::Shown::Bcd, &v, ImGui::GetFontSize() * 7)) set_rom(o.points, v, scene);
        item_tooltip("The long of its record at %06X (BCD digits), copied to its slot's +40.", o.points.address);
    }
    const std::vector<BonusReward> rewards = doc_.inspect().object_drops();
    const auto reward_name = [&](int r) {
        if (r < 0 || r >= static_cast<int>(rewards.size())) return std::string("?");
        const BonusReward &w = rewards[static_cast<size_t>(r)];
        char b[64];
        if (w.points) std::snprintf(b, sizeof b, "%d: %d points", r, w.points);
        else std::snprintf(b, sizeof b, "%d: item %02x, %s", r, w.item, w.what.c_str());
        return std::string(b);
    };
    int sharing = 0;
    if (o.script)
        for (const SceneInfo &s : doc_.inspect().scenes())
            for (const SceneObject &other : s.objects) sharing += other.script == o.script;
    if (o.hp && o.drops.empty()) ImGui::TextDisabled("It drops nothing.");
    for (size_t i = 0; i < o.drops.size(); ++i) {
        const ObjectDrop &d = o.drops[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::AlignTextToFramePadding();
        ImGui::Text("At hit %d it drops", d.hit);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
        if (ImGui::BeginCombo("##drop", reward_name(d.which.value).c_str())) {
            for (int r = 0; r < static_cast<int>(rewards.size()); ++r)
                if (ImGui::Selectable(reward_name(r).c_str(), r == d.which.value) && r != d.which.value) set_rom(d.which, r, scene);
            ImGui::EndCombo();
        }
        item_tooltip("The word of its hit script at %06X (the script at %06X%s): the game's table of drops "
                              "at 5ef6 has the routine that makes it.",
                              d.which.address, o.script,
                              sharing > 1 ? (", which " + std::to_string(sharing - 1) + " other objects run too").c_str() : "");
        if (d.which.value >= 0 && d.which.value < static_cast<int>(rewards.size())) {
            const BonusReward &w = rewards[static_cast<size_t>(d.which.value)];
            if (w.points_rom) {
                ImGui::SameLine();
                int v = 0;
                if (field_input("##worth", w.points_rom, SlotField::Shown::Bcd, &v, ImGui::GetFontSize() * 7))
                    set_rom(w.points_rom, v, scene);
                item_tooltip("Its points, picked up: the routine %06X has them at %06X. Every drop and bonus "
                                      "can reward of this routine gives them.", w.routine, w.points_rom.address);
            }
        }
        ImGui::PopID();
    }
    if (traced_.tracing) {
        ImGui::TextDisabled("Tracing the scene's frames on a copy of the game...");
        return;
    }
    if (traced_.from == traced_.to) {
        ImGui::TextWrapped("The scene isn't on the timeline yet: play to it, and it's traced.");
        return;
    }
    const std::vector<SlotTable> tables = doc_.inspect().slot_tables();
    int table = -1, slot = -1;
    for (size_t t = 0; t < tables.size(); ++t)
        if (tables[t].stride && o.slot >= tables[t].base && o.slot < tables[t].base + tables[t].stride * static_cast<u32>(tables[t].count)) {
            table = static_cast<int>(t);
            slot = static_cast<int>((o.slot - tables[t].base) / tables[t].stride);
        }
    // Its life: the first in its slot (the setup's).
    int me = -1;
    for (size_t i = 0; i < traced_.lives.size() && me < 0; ++i)
        if (traced_.lives[i].table == table && traced_.lives[i].slot == slot) me = static_cast<int>(i);
    if (me < 0) {
        ImGui::TextWrapped("The trace of the scene (frames %d to %d) didn't see it.", traced_.from, traced_.to - 1);
        return;
    }
    const SlotLife &l = traced_.lives[static_cast<size_t>(me)];
    if (o.hp) ImGui::Text("Each stage of it takes %d hit%s (Hits above).", o.hp.value, o.hp.value == 1 ? "" : "s");
    if (!l.points.empty()) {
        if (o.hp) ImGui::SameLine();
        ImGui::Text("It gave %d points, %d frames in.", points_of(l), l.points.front().first);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(traced_.stale ? "Trace again (the ROM changed)" : "Trace again")) trace_scene(scene);
    item_tooltip("Runs the scene's frames of the timeline again (frames %d to %d), watching what the game puts "
                          "in its slots. What an object leaves shows once the timeline shoots it.", traced_.from, traced_.to - 1);
    left_tab(l, left_by(me, scene), scene);
}

void App::undo_step(bool redo) {
    const u64 step = redo ? doc_.redo_step() : doc_.undo_step();
    if (!(redo ? doc_.redo() : doc_.undo())) return;
    // A scene added or moved took "New games begin at" with it: so does
    // taking it back (the timeline runs again after this, from that scene).
    if (const auto moved = scene_moves_.find(step); moved != scene_moves_.end()) {
        const std::vector<int> &to = redo ? moved->second.forth : moved->second.back;
        if (const size_t start = static_cast<size_t>(doc_.inspect().start_scene()); start < to.size())
            doc_.inspect().set_start_scene(to[start]);
    }
    if (const auto moved = step_moves_.find(step); moved != step_moves_.end()) {
        steps_moved(moved->second, !redo);
        const auto now = [&](u32 a) {
            for (const auto &[from, to] : moved->second)
                if ((redo ? from : to) == a) return redo ? to : from;
            return a;
        };
        for (u32 &a : step_sel_) a = now(a);
        hot_step_ = now(hot_step_);
        step_anchor_ = now(step_anchor_);
    }
}

// The timeline's hidden rows and the row kept alone are known by their
// enemies' steps: with the steps moved, the same rows stay hidden (else
// Game would show no enemy at all, the kept row's being nobody's now).
void App::steps_moved(const std::vector<std::pair<u32, u32>> &moved, bool back) {
    const auto now = [&](u32 a) {
        for (const auto &[from, to] : moved)
            if ((back ? to : from) == a) return back ? from : to;
        return a;
    };
    std::set<u32> hidden;
    for (const u32 key : tl_hidden_) hidden.insert(now(key));
    tl_hidden_ = std::move(hidden);
    tl_only_ = now(tl_only_);
}

void App::add_scene(int scene, bool empty) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().add_scene(scene, empty, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.sync() && paused_) timeline_.picture_changed();  // the scenes as they are now
    // New games begin at the scene they did (and again after an undo).
    Inspect &in = doc_.inspect();
    if (in.start_scene() > scene) in.set_start_scene(in.start_scene() + 1);
    {
        SceneMove &move = scene_moves_[doc_.undo_step()];
        const int count = static_cast<int>(in.scenes().size());
        for (int i = 0; i < count; ++i) move.back.push_back(i > scene ? i - 1 : i);
        for (int i = 0; i + 1 < count; ++i) move.forth.push_back(i > scene ? i + 1 : i);
    }
    if (scene_goal_ > scene) ++scene_goal_;
    if (scene_ask_ > scene) ++scene_ask_;
    scene_pick_ = scroll_to_scene_ = scene + 1;
    step_sel_.clear();
    hot_step_ = 0;
    // Every scene's setup reads its colours through the new tables, and the
    // demos' scenes moved: the whole timeline runs again.
    if (doc_.take_bytes_changed()) {
        rom_changed(0);
        traced_.stale = true;
    }
    const std::vector<SceneInfo> &scenes = in.scenes();
    if (scene + 1 < static_cast<int>(scenes.size()))
        message((empty ? "Added " : "Copied to ") + scenes[static_cast<size_t>(scene) + 1].name +
                (empty ? ": no enemies yet; put some in from the Step library and set Enemies." : "."));
}

void App::scene_writes(const ScriptWrites &out, int from_frame, const std::function<void()> &before_rerun) {
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.sync() && paused_) timeline_.picture_changed();
    if (before_rerun) before_rerun();
    if (doc_.take_bytes_changed()) {
        rom_changed(from_frame);
        traced_.stale = true;
    }
}

void App::arrange_scenes(const std::vector<int> &order, int pick) {
    ScriptWrites out;
    std::string error;
    Inspect &in = doc_.inspect();
    if (!in.arrange_scenes(order, free_from(), out, error)) {
        message(error);
        return;
    }
    // New games begin at the scene they did (the first, if it's gone); a
    // new game on its way to a scene goes on to it where it is now.
    const auto place = [&](int was) {
        const auto at = std::find(order.begin(), order.end(), was);
        return at == order.end() ? -1 : static_cast<int>(at - order.begin());
    };
    const int start = std::max(place(in.start_scene()), 0);
    if (scene_goal_ >= 0) scene_goal_ = place(scene_goal_);
    if (scene_ask_ >= 0) scene_ask_ = place(scene_ask_);
    const int count = static_cast<int>(in.scenes().size());
    const u64 before = doc_.undo_step();
    scene_writes(out, 0, [&] { in.set_start_scene(start); });
    if (doc_.undo_step() != before) {
        SceneMove &move = scene_moves_[doc_.undo_step()];
        move.back = order;
        for (int i = 0; i < count; ++i) move.forth.push_back(std::max(place(i), 0));
    }
    scene_pick_ = scroll_to_scene_ = pick;
    step_sel_.clear();
    hot_step_ = 0;
}

void App::hide_objects(int scene, const std::vector<u32> &hide, const std::vector<u32> &show) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().hide_objects(scene, hide, show, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) {
        rom_changed(first_frame_of(scene, scene));
        traced_.stale = true;
    }
}

// The first frame on the timeline that can read spawn `st` of
// scenes()[scene] (with `moves`, the moves it starts with too, in any scene
// that has them). The game reads a step as it runs it, in a frame that
// begins where the script waited: at the step, or at one that gets to it
// without ending the frame (a jump to it, a condition before it or going to
// it, a spawn before it that waits none). Each frame says where it waits,
// so the first frame after one that waits at such a step; else the scene's
// first frame.
int App::spawn_read_at(int scene, const SpawnStep &st, bool moves) const {
    using K = SpawnStep::Kind;
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    std::vector<std::pair<int, u32>> waits;  // scene, step
    int first = first_frame_of(scene, scene);
    for (size_t i = 0; i < scenes.size(); ++i) {
        const std::vector<SpawnStep> &steps = scenes[i].steps;
        std::vector<u32> to;  // the steps that read it, and those that get to them at once
        for (const SpawnStep &x : steps)
            if ((static_cast<int>(i) == scene && x.at == st.at) || (moves && x.kind == K::Spawn && x.moves == st.moves))
                to.push_back(x.at);
        if (to.empty()) continue;
        if (static_cast<int>(i) != scene) first = std::min(first, first_frame_of(static_cast<int>(i), static_cast<int>(i)));
        const auto has = [&](u32 a) { return std::find(to.begin(), to.end(), a) != to.end(); };
        for (bool more = true; more;) {
            more = false;
            for (size_t k = 0; k < steps.size(); ++k) {
                const SpawnStep &p = steps[k];
                if (has(p.at)) continue;
                const u32 next = k + 1 < steps.size() ? steps[k + 1].at : 0;
                const bool at_once = (p.kind == K::Goto && has(p.target)) || (p.kind == K::If && (has(p.target) || has(next))) ||
                                     (p.kind == K::Spawn && p.wait.value == 0 && has(next));
                if (at_once) {
                    to.push_back(p.at);
                    more = true;
                }
            }
        }
        for (u32 a : to) waits.push_back({static_cast<int>(i), a});
    }
    for (int f = 0; f < timeline_.current(); ++f) {
        const FrameState *fs = timeline_.state_at(f);
        if (fs && std::find(waits.begin(), waits.end(), std::pair<int, u32>{fs->scene, fs->script}) != waits.end())
            return f;
    }
    return first;
}

void App::set_rom(const RomValue &v, int value, int scene, int from) {
    const std::span<const u8> rom = doc_.region("maincpu");
    if (!v || v.address + static_cast<u32>(v.size) > rom.size()) return;
    u8 bytes[4];
    if (v.size == 1) {
        bytes[0] = static_cast<u8>(std::clamp(value, 0, 255));
    } else if (v.size == 4) {
        for (int i = 0; i < 4; ++i) bytes[i] = static_cast<u8>(static_cast<u32>(value) >> (24 - 8 * i));
    } else {
        const u16 w = static_cast<u16>(std::clamp(value, -32768, 32767));
        bytes[0] = static_cast<u8>(w >> 8);
        bytes[1] = static_cast<u8>(w);
    }
    doc_.write_bytes("maincpu", v.address, std::span<const u8>(bytes, static_cast<size_t>(v.size)));
    if (doc_.take_bytes_changed()) {
        rom_changed(from >= 0 ? from : first_frame_of(scene, scene));
        traced_.stale = true;
    }
}

// The frames of the timeline where scene `scene` is played first: [from, to).
bool App::scene_frames(int scene, int *from, int *to) const {
    const int n = timeline_.length();
    int f = 0;
    while (f < n) {
        const FrameState *s = timeline_.state_at(f);
        if (s && s->scene == scene) break;
        ++f;
    }
    if (f >= n) return false;
    *from = f;
    while (f < n) {
        const FrameState *s = timeline_.state_at(f);
        if (!s || s->scene != scene) break;
        ++f;
    }
    *to = f;
    return true;
}

void App::trace_scene(int scene) {
    if (trace_job_) {
        trace_job_->stop = true;
        old_traces_.push_back(std::move(trace_job_));
    }
    traced_ = {};
    traced_.scene = scene;
    // While the game runs again, the scene's frames aren't all there: the
    // trace begins once it's done (take_trace()).
    if (catching_up()) {
        traced_.tracing = true;
        return;
    }
    if (!scene_frames(scene, &traced_.from, &traced_.to)) return;
    auto job = std::make_unique<TraceJob>();
    job->from = traced_.from;
    job->to = traced_.to;
    // The game again, from its ROMs as edited, where new games begin, and
    // the timeline's frames from the snapshot before the scene.
    job->thread = std::thread([j = job.get(), set = doc_.loaded_set(), start = doc_.inspect().start_scene(),
                               rec = recording_ ? std::optional<std::pair<int, int>>({recording_->scene, recording_->difficulty})
                                                : std::nullopt,
                               copy = timeline_.copy(traced_.from)]() mutable {
        std::string error;
        if (std::unique_ptr<Game> game = create_game(set, error)) {
            if (Inspect *ins = game->inspect()) {
                ins->set_start_scene(start);
                if (rec) ins->record_demo(rec->first, rec->second);
            }
            Timeline t(*game, std::move(copy));
            t.set_pictures(false);
            j->lives = trace_slots(*game, t, j->from, j->to, &j->stop, false);
        }
        j->done = true;
    });
    trace_job_ = std::move(job);
    traced_.tracing = true;
}

// A trace done: its lives in traced_. Traces stopped end on their own.
void App::take_trace() {
    std::erase_if(old_traces_, [](std::unique_ptr<TraceJob> &j) {
        if (!j->done) return false;
        j->thread.join();
        return true;
    });
    if (traced_.tracing && !trace_job_ && !catching_up()) trace_scene(traced_.scene);
    if (!trace_job_ || !trace_job_->done) return;
    trace_job_->thread.join();
    traced_.lives = std::move(trace_job_->lives);
    traced_.tracing = false;
    trace_job_.reset();
    if (open_after_trace_ && traced_.scene >= 0 && traced_.scene < static_cast<int>(doc_.inspect().scenes().size()))
        for (const SpawnStep &st : doc_.inspect().scenes()[static_cast<size_t>(traced_.scene)].steps)
            if (st.at == open_after_trace_) {
                open_spawn_sprites(traced_.scene, st);
                break;
            }
    open_after_trace_ = 0;
    // A long written in halves: a zero high half can match the wrong word of
    // the long the game read (the newest read of 0). Where the ROM, as it is
    // now, holds it just before the low half, it came from there.
    const std::span<const u8> rom = doc_.region("maincpu");
    const Inspect &ins = doc_.inspect();
    for (SlotLife &l : traced_.lives)
        for (TracedField &hi : l.fields) {
            const TracedField *lo = l.field(hi.offset + 2);
            if (ins.slot_field(l.table, hi.offset).size != 4 || !lo || !hi.found || !lo->found || hi.size != 2 ||
                hi.rom + 2 == lo->rom || lo->rom < 2 || lo->rom > rom.size())
                continue;
            if ((rom[lo->rom - 2] << 8 | rom[lo->rom - 1]) == static_cast<int>(hi.value)) hi.rom = lo->rom - 2;
        }
}

void App::stop_traces() {
    if (tile_job_) {
        tile_job_->stop = true;
        tile_job_->thread.join();
        tile_job_.reset();
    }
    if (trace_job_) old_traces_.push_back(std::move(trace_job_));
    for (std::unique_ptr<TraceJob> &j : old_traces_) {
        j->stop = true;
        j->thread.join();
    }
    old_traces_.clear();
}

// A frame of the game's animations, as it draws it, `zoom` times.
void App::frame_preview(u32 frame, u32 attr, float zoom) { sprites_preview(doc_.inspect().frame_sprites(frame, attr), zoom); }

bool App::life_animation(const SlotLife &life, int scene, float zoom) {
    LifeLook &l = life_look_;
    const int to = traced_.to;
    if (l.revision != doc_.revision() || l.scene != scene || l.first != life.first || l.slot != life.slot || l.to != to) {
        l.revision = doc_.revision();
        l.scene = scene;
        l.first = life.first;
        l.slot = life.slot;
        l.to = to;
        l.steps.clear();
        l.total = 0;
        const SlotTable *t = nullptr;
        const std::vector<SlotTable> tables = doc_.inspect().slot_tables();
        if (life.table >= 0 && life.table < static_cast<int>(tables.size())) t = &tables[static_cast<size_t>(life.table)];
        if (!t || t->frame < 0) return false;
        // Each change of its frame or attribute starts a step.
        std::vector<int> at;
        for (const int off : {t->frame, t->attr, t->attr >= 0 ? t->attr + 1 : -1})
            if (const TracedField *f = off >= 0 ? life.field(off) : nullptr)
                for (const TracedField::Change &c : f->changes) at.push_back(c.frame);
        std::sort(at.begin(), at.end());
        at.erase(std::unique(at.begin(), at.end()), at.end());
        const int end = (life.last >= 0 ? life.last : to) - life.first;
        bool any = false;
        for (size_t k = 0; k < at.size(); ++k) {
            const TracedField::Change *fr = life.change_at(t->frame, at[k]);
            if (!fr) continue;
            const TracedField::Change *aw = t->attr >= 0 ? life.change_at(t->attr, at[k]) : nullptr;
            const TracedField::Change *col = t->attr >= 0 ? life.change_at(t->attr + 1, at[k]) : nullptr;
            u32 attr = 0;
            if (aw) attr = aw->size == 1 ? aw->value << 8 : aw->size == 4 ? aw->value >> 16 : aw->value;
            if (col && col->size == 1 && (!aw || aw->size == 1 || col->frame >= aw->frame)) attr = (attr & 0xff00) | col->value;
            const u32 frame = fr->size == 4 ? fr->value >> 16 : fr->value;
            const int next = k + 1 < at.size() ? at[k + 1] : std::max(end, at[k] + 1);
            const int frames = std::clamp(next - at[k], 1, 120);  // a long hold: two seconds of it
            std::vector<SpriteInfo> parts = doc_.inspect().frame_sprites(frame, attr);
            for (const SpriteInfo &s : parts) {
                const int w = s.w * doc_.tile_w(s.bank), h = s.h * doc_.tile_h(s.bank);
                l.box = any ? std::array<int, 4>{std::min(l.box[0], s.x), std::min(l.box[1], s.y), std::max(l.box[2], s.x + w),
                                                 std::max(l.box[3], s.y + h)}
                            : std::array<int, 4>{s.x, s.y, s.x + w, s.y + h};
                any = true;
            }
            // The same picture again: the step before shows longer.
            if (!l.steps.empty() && l.steps.back().first.size() == parts.size() &&
                std::equal(parts.begin(), parts.end(), l.steps.back().first.begin(), [](const SpriteInfo &a, const SpriteInfo &b) {
                    return a.tiles == b.tiles && a.x == b.x && a.y == b.y && a.colour == b.colour && a.flip_x == b.flip_x &&
                           a.flip_y == b.flip_y;
                })) {
                l.steps.back().second += frames;
            } else {
                l.steps.push_back({std::move(parts), frames});
            }
            l.total += frames;
        }
        if (!any) l.steps.clear();
    }
    if (l.steps.empty()) return false;
    int t = static_cast<int>(ImGui::GetTime() * doc_.game().video().refresh_hz) % std::max(l.total, 1);
    size_t step = 0;
    while (step + 1 < l.steps.size() && t >= l.steps[step].second) t -= l.steps[step++].second;
    sprites_preview(l.steps[step].first, zoom, &l.tex, &l.box);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("As the trace saw it, round and round: %zu pictures, %d frames%s", l.steps.size(), l.total,
                          l.steps.size() == 1 ? " (it kept one look)" : "");
    return true;
}

void App::sprites_preview(const std::vector<SpriteInfo> &parts, float zoom, Texture *tex, const std::array<int, 4> *box,
                          const Recolour *recolour) {
    const std::vector<GfxBank> &banks = doc_.banks();
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool any = box != nullptr;
    if (box) x0 = (*box)[0], y0 = (*box)[1], x1 = (*box)[2], y1 = (*box)[3];
    for (const SpriteInfo &s : parts) {
        if (box || s.bank < 0 || s.bank >= static_cast<int>(banks.size())) continue;
        const gfx::Layout &l = banks[static_cast<size_t>(s.bank)].layout;
        const int w = s.w * l.width, h = s.h * l.height;
        x0 = any ? std::min(x0, s.x) : s.x;
        y0 = any ? std::min(y0, s.y) : s.y;
        x1 = any ? std::max(x1, s.x + w) : s.x + w;
        y1 = any ? std::max(y1, s.y + h) : s.y + h;
        any = true;
    }
    const int pw = std::min(x1 - x0, 256), ph = std::min(y1 - y0, 256);
    if (!any || pw <= 0 || ph <= 0) {
        ImGui::Dummy(ImVec2(32 * zoom, 32 * zoom));
        return;
    }
    preview_px_.assign(static_cast<size_t>(pw) * ph, 0);
    u32 tile[256];
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {  // the first on top
        const SpriteInfo &s = *it;
        if (s.bank < 0 || s.bank >= static_cast<int>(banks.size())) continue;
        const gfx::Layout &l = banks[static_cast<size_t>(s.bank)].layout;
        if (l.width * l.height > 256) continue;
        for (int r = 0; r < s.h; ++r)
            for (int c = 0; c < s.w; ++c) {
                tile_pixels(s.bank, s.tiles[static_cast<size_t>(r * s.w + c)], s.colour, tile, l.width, false, recolour);
                const int tc = s.flip_x ? s.w - 1 - c : c, tr = s.flip_y ? s.h - 1 - r : r;
                for (int y = 0; y < l.height; ++y)
                    for (int x = 0; x < l.width; ++x) {
                        const u32 px = tile[(s.flip_y ? l.height - 1 - y : y) * l.width + (s.flip_x ? l.width - 1 - x : x)];
                        const int dx = s.x - x0 + tc * l.width + x, dy = s.y - y0 + tr * l.height + y;
                        if (px && dx >= 0 && dy >= 0 && dx < pw && dy < ph) preview_px_[static_cast<size_t>(dy) * pw + dx] = px;
                    }
            }
    }
    Texture &t = tex ? *tex : preview_tex_;
    t.update(renderer_, pw, ph, preview_px_.data());
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 e(o.x + pw * zoom, o.y + ph * zoom);
    ImGui::Dummy(ImVec2(pw * zoom, ph * zoom));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, e, im_colour(kBackdrop));
    add_pixels(dl, t.id(), o, e);
}

// The database: what the game's scenes bring, found by playing each from its
// start (CatalogScan), by level or all as one, a table a kind.
void App::database_window() {
    if (focus_database_) {
        ImGui::SetNextWindowFocus();
        focus_database_ = false;
    }
    // A tab behind the Editor and the Scenes at first.
    if (!ImGui::Begin("Database", &show_database_, ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        return;
    }
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    if (doc_.inspect().catalog_tables().empty() || scenes.empty()) {
        ImGui::TextWrapped("The database knows only Blood Bros. for now.");
        ImGui::End();
        return;
    }
    if (scan_ && scan_->finished()) {
        const std::string error = scan_->error();
        catalog_ = scan_->take();
        scan_.reset();
        db_looks_.clear();
        if (!error.empty()) message("database: " + error);
    }
    // The scenes' objects aren't played for: read from the program as it is
    // now, again after each edit.
    if (db_objects_revision_ != doc_.revision()) {
        db_objects_revision_ = doc_.revision();
        db_objects_.clear();
        for (int sc = 0; sc < static_cast<int>(scenes.size()); ++sc)
            for (CatalogObject &o : scene_objects(doc_.inspect(), sc)) db_objects_.push_back(std::move(o));
    }
    if (scan_) {
        const int n = scan_->scenes();
        char text[64];
        std::snprintf(text, sizeof text, "scene %d of %d", std::min(scan_->done() + 1, std::max(n, 1)), n);
        ImGui::ProgressBar(n ? static_cast<float>(scan_->done()) / static_cast<float>(n) : 0.0f, ImVec2(200 * scale_, 0), text);
        ImGui::SameLine();
        if (ImGui::Button("Stop")) scan_.reset();
    } else if (ImGui::Button(catalog_.entries.empty() ? "Scan" : "Scan again")) {
        scan_ = std::make_unique<CatalogScan>(doc_.loaded_set());
    }
    item_tooltip("Plays every scene from its start in a game of its own: a coin, start, then moving about, "
                          "firing and throwing dynamite. The ROMs as edited so far.");
    if (catalog_.entries.empty() && db_objects_.empty()) {
        ImGui::End();
        return;
    }
    ImGui::SameLine();
    ImGui::RadioButton("By level", &db_group_, 0);
    ImGui::SameLine();
    ImGui::RadioButton("All", &db_group_, 1);
    ImGui::SameLine();
    ImGui::Checkbox("Effects", &db_effects_);
    item_tooltip("What the enemy table holds that has no box to hit: smoke, blasts...");
    ImGui::SameLine();
    ImGui::Checkbox("Play", &db_play_);
    item_tooltip("Plays each object: its states, a while each, then how it falls with what goes with it, "
                          "frame by frame as the game's code runs it");
    if (catalog_.entries.empty() && !scan_)
        ImGui::TextWrapped("Scan to see the enemies, people and animals, items and weapons of each level, with how they "
                           "move. It takes about half a minute. The objects are read from the program.");

    std::vector<std::string> stages;
    for (const SceneInfo &sc : scenes) {
        const std::string st = stage_of(sc.name);
        if (std::find(stages.begin(), stages.end(), st) == stages.end()) stages.push_back(st);
    }
    const int groups = db_group_ ? 1 : static_cast<int>(stages.size());
    ImGui::BeginChild("groups");
    for (int gi = 0; gi < groups; ++gi) {
        const std::function<bool(int)> in_level = [&](int scene) {
            return db_group_ || (scene >= 0 && scene < static_cast<int>(scenes.size()) &&
                                 stage_of(scenes[static_cast<size_t>(scene)].name) == stages[static_cast<size_t>(gi)]);
        };
        const std::string label = (db_group_ ? std::string("All") : "Level " + stages[static_cast<size_t>(gi)]) + "###level" +
                                  std::to_string(gi);
        if (!ImGui::CollapsingHeader(label.c_str(), gi == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0)) continue;
        ImGui::PushID(gi);
        using K = CatalogEntry::Kind;
        for (K kind : {K::Enemy, K::Npc, K::Item, K::Weapon, K::Effect}) {
            if (kind == K::Effect && !db_effects_) continue;
            std::vector<const CatalogEntry *> list;
            for (const CatalogEntry &e : catalog_.entries)
                if (e.kind == kind && std::any_of(e.scenes.begin(), e.scenes.end(), [&](const auto &s) { return in_level(s.first); }))
                    list.push_back(&e);
            if (!list.empty()) database_table(kind, list, in_level);
        }
        std::vector<const CatalogObject *> objects;
        for (const CatalogObject &o : db_objects_)
            if (in_level(o.scene)) objects.push_back(&o);
        if (!objects.empty()) database_objects(objects);
        database_cans(in_level);
        ImGui::PopID();
    }
    database_extras();
    ImGui::EndChild();
    ImGui::End();
}

void App::database_table(CatalogEntry::Kind kind, const std::vector<const CatalogEntry *> &entries,
                         const std::function<bool(int)> &in_level) {
    using K = CatalogEntry::Kind;
    static const char *const names[] = {"Enemies", "NPCs", "Items", "Weapons", "Effects"};
    static const char *const about[] = {
        "In the enemy table, with hits to take and points to give.",
        ("In the enemy table, but shots don't take them down (no hits, or 99 and more) or they give no points: "
         "people and animals."),
        "What falls: the falling things' table.",
        "The players' shots, and what enemies fire and throw.",
        "In the enemy table with no box to hit.",
    };
    const int k = static_cast<int>(kind);
    const std::string title = std::string(names[k]) + " (" + std::to_string(entries.size()) + ")";
    ImGui::SeparatorText(title.c_str());
    item_tooltip("%s", about[k]);
    const bool weapons = kind == K::Weapon || kind == K::Item;
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable(names[k], weapons ? 6 : 8, flags)) return;
    ImGui::TableSetupColumn("#");
    ImGui::TableSetupColumn("Look");
    ImGui::TableSetupColumn("Type");
    ImGui::TableSetupColumn("Came", ImGuiTableColumnFlags_WidthStretch);
    if (weapons) {
        ImGui::TableSetupColumn(kind == K::Item ? "Fell near" : "Damage / sent by");
    } else {
        ImGui::TableSetupColumn("Hits");
        ImGui::TableSetupColumn("Points");
        ImGui::TableSetupColumn("Box");
    }
    ImGui::TableSetupColumn("Picture");
    ImGui::TableHeadersRow();
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    for (size_t row = 0; row < entries.size(); ++row) {
        const CatalogEntry *e = entries[row];
        ImGui::PushID(e);
        ImGui::TableNextRow();
        index_cell(row);
        ImGui::TableNextColumn();
        database_look(*e);
        ImGui::TableNextColumn();
        ImGui::Text("%02x", e->type);
        if (kind == K::Weapon) ImGui::TextDisabled("%s", catalog_.tables[static_cast<size_t>(e->table)].name.c_str());
        ImGui::TableNextColumn();
        CatalogEntry::Came came;
        std::string where;
        for (const auto &[scene, c] : e->scenes) {
            if (!in_level(scene)) continue;
            came.lives += c.lives;
            came.scripted += c.scripted;
            if (scene >= 0 && scene < static_cast<int>(scenes.size())) where += (where.empty() ? "" : " ") + scenes[static_cast<size_t>(scene)].name;
        }
        ImGui::Text("%d %s", came.lives, came.lives == 1 ? "time" : "times");
        if (!where.empty()) ImGui::TextDisabled("%s", where.c_str());
        if (came.scripted) ImGui::TextDisabled("%d by the scenes' scripts", came.scripted);
        ImGui::TableNextColumn();
        auto types = [](const std::set<int> &s) {
            std::string out;
            for (int t : s) {
                char b[8];
                std::snprintf(b, sizeof b, "%s%02x", out.empty() ? "" : " ", t);
                out += b;
            }
            return out;
        };
        if (weapons) {
            if (!e->damage.empty()) {
                std::string d;
                for (int v : e->damage) d += (d.empty() ? "" : ", ") + std::to_string(v);
                ImGui::Text("damage %s", d.c_str());
            }
            if (!e->sent_by.empty()) {
                const std::string by = types(e->sent_by);
                ImGui::TextWrapped(kind == K::Item ? "%s" : "by %s", by.c_str());
                item_tooltip("Types of the enemies nearest where it came in");
            }
            if (e->points) ImGui::Text("%d points", e->points);
        } else {
            if (e->hits >= 0) ImGui::Text("%d", e->hits);
            ImGui::TableNextColumn();
            ImGui::Text("%d", e->points);
            ImGui::TableNextColumn();
            if (e->half_w || e->half_h) ImGui::Text("%dx%d", 2 * e->half_w, 2 * e->half_h);
        }
        ImGui::TableNextColumn();
        if (!e->animation.empty()) {
            const AnimStep &first = e->animation.front();
            char name[32];
            std::snprintf(name, sizeof name, "%s_%02x_frame_%x", names[k], e->type, first.frame);
            sprites_png_buttons(doc_.inspect().frame_sprites(first.frame, first.attr), name, &e->palette);
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// The entry's animation as it moved, round and round, in the colours it had.
void App::database_look(const CatalogEntry &e) {
    DbLook &l = db_looks_[{e.extra >= 0 ? 1000 + e.extra : e.table, e.type}];
    if (l.revision != doc_.revision() || l.grey != grey_) {
        l.revision = doc_.revision();
        l.grey = grey_;
        l.shown = -1;
        l.steps.clear();
        const PenColour pen = palette_pens(e.palette);
        std::vector<SpritesPicture> pictures;
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        for (const AnimStep &s : e.animation) {
            pictures.push_back(sprites_picture(doc_, doc_.inspect().frame_sprites(s.frame, s.attr), pen));
            const SpritesPicture &p = pictures.back();
            if (!p.picture.w || !p.picture.h) continue;
            const bool first = x0 == x1;
            x0 = first ? p.x : std::min(x0, p.x);
            y0 = first ? p.y : std::min(y0, p.y);
            x1 = first ? p.x + p.picture.w : std::max(x1, p.x + p.picture.w);
            y1 = first ? p.y + p.picture.h : std::max(y1, p.y + p.picture.h);
        }
        l.w = std::min(x1 - x0, 256);
        l.h = std::min(y1 - y0, 256);
        if (l.w > 0 && l.h > 0)
            for (const SpritesPicture &p : pictures) {
                std::vector<u32> px(static_cast<size_t>(l.w) * l.h, 0);
                for (int y = 0; y < p.picture.h; ++y)
                    for (int x = 0; x < p.picture.w; ++x) {
                        const int dx = p.x - x0 + x, dy = p.y - y0 + y;
                        if (dx < l.w && dy < l.h) px[static_cast<size_t>(dy) * l.w + dx] = p.picture.px[static_cast<size_t>(y) * p.picture.w + x];
                    }
                l.steps.push_back(std::move(px));
            }
    }
    const float box = 72 * scale_;
    if (l.steps.empty()) {
        ImGui::Dummy(ImVec2(box, box / 2));
        return;
    }
    int total = 0;
    for (const AnimStep &s : e.animation) total += s.frames;
    int t = static_cast<int>(ImGui::GetTime() * 60.0) % std::max(total, 1), step = 0;
    while (step + 1 < static_cast<int>(e.animation.size()) && t >= e.animation[static_cast<size_t>(step)].frames)
        t -= e.animation[static_cast<size_t>(step++)].frames;
    step = std::min(step, static_cast<int>(l.steps.size()) - 1);
    if (step != l.shown) {
        l.tex.update(renderer_, l.w, l.h, l.steps[static_cast<size_t>(step)].data());
        l.shown = step;
    }
    const float zoom = std::min({2.0f * scale_, box / static_cast<float>(l.w), box / static_cast<float>(l.h)});
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 end(o.x + l.w * zoom, o.y + l.h * zoom);
    ImGui::Dummy(ImVec2(std::max(l.w * zoom, box), l.h * zoom));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, end, im_colour(kBackdrop));
    add_pixels(dl, l.tex.id(), o, end);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%zu frames of animation, %d frames round", e.animation.size(), total);
}

// What the game has that a scan doesn't meet in play: what a patched play
// of a scene showed of it, or what it is.
void App::database_extras() {
    if (catalog_.extras.empty() && db_extras_revision_ != doc_.revision()) {
        db_extras_revision_ = doc_.revision();
        db_extras_ = doc_.inspect().catalog_extras();
    }
    const std::vector<CatalogExtra> &extras = catalog_.extras.empty() ? db_extras_ : catalog_.extras;
    if (extras.empty()) return;
    const std::string label = "Not met in play (" + std::to_string(extras.size()) + ")###extras";
    if (!ImGui::CollapsingHeader(label.c_str())) return;
    ImGui::TextWrapped("What the program has that no scene shows, or too seldom for a scan to meet. A scan plays a scene "
                       "again with the program changed for that play alone, to see it; the ROMs stay as they are.");
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("extras", 5, flags)) return;
    ImGui::TableSetupColumn("#");
    ImGui::TableSetupColumn("Look");
    ImGui::TableSetupColumn("What");
    ImGui::TableSetupColumn("Where");
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    for (size_t i = 0; i < extras.size(); ++i) {
        const CatalogExtra &x = extras[i];
        const CatalogEntry *seen = i < catalog_.seen.size() && !catalog_.seen[i].animation.empty() ? &catalog_.seen[i] : nullptr;
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        index_cell(i);
        ImGui::TableNextColumn();
        if (seen) database_look(*seen);
        else if (!x.text.empty()) ImGui::TextUnformatted(x.text.c_str());
        else if (x.scene >= 0) ImGui::TextDisabled(catalog_.extras.empty() ? "Scan to see it" : "not seen");
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(x.name.c_str());
        if (x.scene >= 0) {
            ImGui::TextDisabled("type %02x%s", x.type, x.in_play ? ", in play" : "");
            if (seen) {
                if (seen->hits >= 0) ImGui::TextDisabled("%d hit%s", seen->hits, seen->hits == 1 ? "" : "s");
                if (seen->half_w || seen->half_h) ImGui::TextDisabled("box %dx%d", 2 * seen->half_w, 2 * seen->half_h);
            }
        }
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(x.address.c_str());
        if (x.scene >= 0 && x.scene < static_cast<int>(scenes.size()))
            ImGui::TextDisabled("played in %s", scenes[static_cast<size_t>(x.scene)].name.c_str());
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", x.about.c_str());
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// A picture of the can: `frame` with `attr`, in `scene`'s colours.
void App::can_look(u32 frame, int attr, int scene, float box) {
    DbCanLook &l = db_can_looks_[{frame, attr, scene}];
    if (l.revision != doc_.revision() || l.grey != grey_) {
        l.revision = doc_.revision();
        l.grey = grey_;
        std::vector<u32> palette = doc_.inspect().scene_palette(scene);
        if (palette.empty()) palette = doc_.inspect().palette();
        const SpritesPicture p =
            sprites_picture(doc_, doc_.inspect().frame_sprites(frame, static_cast<u32>(attr)), palette_pens(palette));
        l.w = p.picture.w;
        l.h = p.picture.h;
        if (l.w > 0 && l.h > 0) l.tex.update(renderer_, l.w, l.h, p.picture.px.data());
    }
    box *= scale_;
    if (l.w <= 0 || l.h <= 0) {
        ImGui::Dummy(ImVec2(box, box));
        return;
    }
    const float zoom = std::min({2.0f * scale_, box / static_cast<float>(l.w), box / static_cast<float>(l.h)});
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 end(o.x + l.w * zoom, o.y + l.h * zoom);
    ImGui::Dummy(ImVec2(std::max(l.w * zoom, box), l.h * zoom));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, end, im_colour(kBackdrop));
    add_pixels(dl, l.tex.id(), o, end);
}

// The level's bonus cans, to move, give other rewards, add and take out.
void App::database_cans(const std::function<bool(int)> &in_level) {
    Inspect &in = doc_.inspect();
    if (db_cans_revision_ != doc_.revision()) {
        db_cans_revision_ = doc_.revision();
        db_cans_ = in.bonus_cans();
    }
    const BonusCans &c = db_cans_;
    const std::vector<SceneInfo> &scenes = in.scenes();
    if (!c.found || c.own.size() != scenes.size()) return;
    std::vector<int> own;  // the level's scenes with cans of their own
    for (int sc = 0; sc < static_cast<int>(scenes.size()); ++sc)
        if (c.own[static_cast<size_t>(sc)] && in_level(sc)) own.push_back(sc);
    if (own.empty()) return;
    std::vector<size_t> mine;
    for (size_t i = 0; i < c.cans.size(); ++i)
        if (in_level(c.cans[i].scene)) mine.push_back(i);
    const auto count = [&](const std::vector<BonusCan> &cans, int scene) {
        return static_cast<int>(std::count_if(cans.begin(), cans.end(), [&](const BonusCan &k) { return k.scene == scene; }));
    };
    const std::string title = "Bonus cans (" + std::to_string(mine.size()) + ")";
    ImGui::SeparatorText(title.c_str());
    item_tooltip("What each scene puts in as it begins for gunshots to kick about (type %02x). Every seventh "
                          "kick gives its first reward, then its later one each time after. A scene can have %d: the "
                          "first in the game's own table, the others in a block of the editor's in free space.",
                          c.type, c.most);
    const auto reward_name = [&](int r) -> std::string {
        if (r < 0 || r >= static_cast<int>(c.rewards.size())) return "?";
        const BonusReward &w = c.rewards[static_cast<size_t>(r)];
        char b[48];
        if (w.points) std::snprintf(b, sizeof b, "%d points", w.points);
        else std::snprintf(b, sizeof b, "item %02x", w.item);
        return b;
    };
    std::vector<BonusCan> want = c.cans;
    std::string done;
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (!mine.empty() && ImGui::BeginTable("cans", 9, flags)) {
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("Look");
        ImGui::TableSetupColumn("Scene");
        ImGui::TableSetupColumn("X");
        ImGui::TableSetupColumn("Y");
        ImGui::TableSetupColumn("Depth");
        ImGui::TableSetupColumn("First reward");
        ImGui::TableSetupColumn("Later reward");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        size_t gone = SIZE_MAX;
        for (size_t row = 0; row < mine.size(); ++row) {
            const size_t i = mine[row];
            BonusCan &k = want[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            index_cell(row);
            ImGui::TableNextColumn();
            if (!c.frames.empty()) can_look(c.frames.front(), k.attr, k.scene, 40);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(60 * scale_);
            if (ImGui::BeginCombo("##scene", scenes[static_cast<size_t>(k.scene)].name.c_str())) {
                for (const int sc : own) {
                    const bool full = sc != k.scene && count(want, sc) >= c.most;
                    if (ImGui::Selectable(scenes[static_cast<size_t>(sc)].name.c_str(), sc == k.scene,
                                          full ? ImGuiSelectableFlags_Disabled : 0) &&
                        sc != k.scene) {
                        k.scene = sc;
                        done = "A can moved to scene " + scenes[static_cast<size_t>(sc)].name + ".";
                    }
                }
                ImGui::EndCombo();
            }
            const auto number = [&](const char *id, int &v, const char *about, const char *what) {
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(90 * scale_);
                int n = v;
                if (ImGui::InputInt(id, &n, 1, 16)) {
                    n = std::clamp(n, 0, 255);
                    if (n != v) {
                        v = n;
                        done = std::string("A can's ") + what + " changed.";
                    }
                }
                item_tooltip("%s", about);
            };
            number("##x", k.x, "Its x as it comes in: 0-255 across the screen.", "x");
            number("##y", k.y, "Its y as it comes in, on the ground: the higher, the lower down the screen.", "y");
            number("##depth", k.depth, "Its draw order among the sprites: the higher, the nearer. The game's own cans have "
                                       "it about their y.", "depth");
            for (int which = 0; which < 2; ++which) {
                ImGui::TableNextColumn();
                int &r = which ? k.later : k.first;
                if (r >= 0 && r < static_cast<int>(c.rewards.size()) && !c.rewards[static_cast<size_t>(r)].frames.empty()) {
                    can_look(c.rewards[static_cast<size_t>(r)].frames.front(), 0, k.scene, 28);
                    ImGui::SameLine();
                }
                ImGui::SetNextItemWidth(110 * scale_);
                if (ImGui::BeginCombo(which ? "##later" : "##first", reward_name(r).c_str())) {
                    for (int o = 0; o < static_cast<int>(c.rewards.size()); ++o) {
                        ImGui::PushID(o);
                        if (!c.rewards[static_cast<size_t>(o)].frames.empty()) {
                            can_look(c.rewards[static_cast<size_t>(o)].frames.front(), 0, k.scene, 28);
                            ImGui::SameLine();
                        }
                        if (ImGui::Selectable(reward_name(o).c_str(), o == r) && o != r) {
                            r = o;
                            done = which ? "A can's later reward changed." : "A can's first reward changed.";
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                item_tooltip(which ? "What it gives every seventh kick after the first reward."
                                            : "What it gives the first time it has been kicked seven times.");
            }
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("Take out")) gone = i;
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (gone != SIZE_MAX) {
            want.erase(want.begin() + static_cast<std::ptrdiff_t>(gone));
            done = "A can taken out.";
        }
    }
    // A new can: like the level's last, in its scene if it has room, else in
    // the first of the level's scenes that has.
    int to = mine.empty() ? own.front() : c.cans[mine.back()].scene;
    if (count(want, to) >= c.most)
        for (const int sc : own)
            if (count(want, sc) < c.most) {
                to = sc;
                break;
            }
    ImGui::BeginDisabled(count(want, to) >= c.most);
    if (ImGui::Button("Add a can")) {
        BonusCan k = mine.empty() ? (c.cans.empty() ? BonusCan{} : c.cans.front()) : c.cans[mine.back()];
        k.scene = to;
        k.x = k.x < 128 ? k.x + 32 : k.x - 32;
        // After the scene's last can, so a scene's cans stay together.
        size_t at = 0;
        for (size_t i = 0; i < want.size(); ++i)
            if (want[i].scene <= to) at = i + 1;
        want.insert(want.begin() + static_cast<std::ptrdiff_t>(at), k);
        done = "A can added to scene " + scenes[static_cast<size_t>(to)].name + ".";
    }
    ImGui::EndDisabled();
    item_tooltip("A can like the level's last one, a little aside, in scene %s; then pick its scene, place and "
                          "rewards. A scene can have %d.",
                          scenes[static_cast<size_t>(to)].name.c_str(), c.most);
    if (!done.empty()) {
        ScriptWrites out;
        std::string error;
        if (!in.set_bonus_cans(want, free_from(), out, error)) {
            message(error);
        } else {
            doc_.begin_edit();
            for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
            doc_.end_edit();
            if (doc_.take_bytes_changed()) rom_changed(0);
            message(done);
        }
    }
}

// Each object of a scene as the game's code has it, whole, in its scene's
// colours: a tile object its area of its layer, a sprite object its frame;
// as set up, then each state its script's steps leave it in. The state
// shown is the picture to write out and read back.
void App::database_objects(const std::vector<const CatalogObject *> &objects) {
    const std::string title = "Objects (" + std::to_string(objects.size()) + ")";
    ImGui::SeparatorText(title.c_str());
    item_tooltip("The objects each scene's setup puts on screen, read from the program: the tile objects from the "
                          "maps it copies into the layers, the sprite objects from their frames; then the state each step "
                          "of an object's script leaves it in (a step a hit), and how the scene's code makes it fall");
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("objects", 8, flags)) return;
    ImGui::TableSetupColumn("#");
    ImGui::TableSetupColumn("Look");
    ImGui::TableSetupColumn("Type");
    ImGui::TableSetupColumn("Scene", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Hits");
    ImGui::TableSetupColumn("Box");
    ImGui::TableSetupColumn("Falls");
    ImGui::TableSetupColumn("Picture");
    ImGui::TableHeadersRow();
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    const std::vector<TileLayer> layers = doc_.inspect().tile_layers();
    const float box = 72 * scale_;
    constexpr int kPlaying = 1 << 24;
    const long now = static_cast<long>(ImGui::GetTime() * 60.0);
    for (size_t row = 0; row < objects.size(); ++row) {
        const CatalogObject *o = objects[row];
        const size_t index = static_cast<size_t>(o - db_objects_.data());
        const int states = static_cast<int>(o->states.size());
        ImGui::PushID(static_cast<int>(index));
        ImGui::TableNextRow();
        index_cell(row);
        ImGui::TableNextColumn();
        DbObjectLook &l = db_object_looks_[index];
        l.state = std::clamp(l.state, 0, std::max(states - 1, 0));
        const std::vector<SpriteInfo> none, &shown = states ? o->states[static_cast<size_t>(l.state)] : none;
        const bool playing = db_play_ && !o->play.empty();
        if (playing && l.box_revision != doc_.revision()) {
            l.box_revision = doc_.revision();
            l.box = play_box(doc_, o->play);
            l.frames = 0;
            for (const LookFrame &f : o->play) l.frames += std::max(f.frames, 1);
        }
        // The picture of the play now: the game's frames go on at 60 a second.
        int want = l.state;
        if (playing && l.frames > 0) {
            const long t = now % l.frames;
            long start = 0;
            size_t k = 0;
            while (k + 1 < o->play.size() && start + std::max(o->play[k].frames, 1) <= t) start += std::max(o->play[k++].frames, 1);
            want = kPlaying + static_cast<int>(k);
        }
        const bool seen = ImGui::IsRectVisible(ImVec2(box, box));
        if (seen && (l.revision != doc_.revision() || l.grey != grey_ || l.drawn != want)) {
            l.revision = doc_.revision();
            l.grey = grey_;
            l.drawn = want;
            const Picture p = want >= kPlaying
                                  ? play_picture(doc_, o->play[static_cast<size_t>(want - kPlaying)].sprites, l.box,
                                                 palette_pens(o->palette))
                                  : sprites_picture(doc_, shown, palette_pens(o->palette)).picture;
            l.w = p.w;
            l.h = p.h;
            if (l.w > 0 && l.h > 0) l.tex.update(renderer_, l.w, l.h, p.px.data());
        }
        if (l.w > 0 && l.h > 0) {
            const float zoom = std::min({2.0f * scale_, box / static_cast<float>(l.w), box / static_cast<float>(l.h)});
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const ImVec2 end(at.x + l.w * zoom, at.y + l.h * zoom);
            ImGui::Dummy(ImVec2(std::max(l.w * zoom, box), l.h * zoom));
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(at, end, im_colour(kBackdrop));
            add_pixels(dl, l.tex.id(), at, end);
            if (ImGui::IsItemHovered()) {
                if (playing)
                    ImGui::SetTooltip("%dx%d pixels, %zu pictures over %.1f seconds", l.w, l.h, o->play.size(),
                                      static_cast<double>(l.frames) / 60.0);
                else
                    ImGui::SetTooltip("%dx%d pixels, %zu %s", l.w, l.h, shown.size(), o->layer >= 0 ? "cells" : "sprites");
            }
        } else {
            ImGui::TextDisabled("nothing to show");
            item_tooltip("A box with no frame or cells of its own");
        }
        if (states > 1) {
            ImGui::SetNextItemWidth(box);
            ImGui::SliderInt("##state", &l.state, 0, states - 1, l.state ? "step %d" : "as set up");
            item_tooltip("%d states: as the scene sets it up, then after each step of its script that changes it. "
                                  "The one picked is what PNG out writes%s",
                                  states, playing ? " (Play off to see it here)" : "");
        }
        ImGui::TableNextColumn();
        const SceneObject &so = o->object;
        ImGui::Text("%02x", so.type);
        if (o->count > 1) {
            ImGui::SameLine();
            ImGui::TextDisabled("x%d", o->count);
        }
        if (o->layer >= 0 && o->layer < static_cast<int>(layers.size())) ImGui::TextDisabled("%s", layers[static_cast<size_t>(o->layer)].name.c_str());
        else ImGui::TextDisabled("Sprites");
        item_tooltip("Its record at %05x in the program ROM", so.record);
        ImGui::TableNextColumn();
        if (o->scene >= 0 && o->scene < static_cast<int>(scenes.size())) ImGui::TextUnformatted(scenes[static_cast<size_t>(o->scene)].name.c_str());
        ImGui::TableNextColumn();
        if (so.hp.value > 0) ImGui::Text("%d", so.hp.value);
        ImGui::TableNextColumn();
        if (so.half_w.value > 0 && so.half_h.value > 0) ImGui::Text("%dx%d", 2 * so.half_w.value, 2 * so.half_h.value);
        ImGui::TableNextColumn();
        // What falls with what, as the scene's routine of each frame has it.
        auto records = [](const std::vector<u32> &list) {
            std::string out;
            for (size_t i = 0; i < list.size() && i < 12; ++i) {
                char r[16];
                std::snprintf(r, sizeof r, "%s%05x", i ? ", " : "", list[i]);
                out += r;
            }
            if (list.size() > 12) out += ", ...";
            return out;
        };
        if (o->falls && !o->lead) {
            if (o->with.empty()) ImGui::TextUnformatted("yes");
            else ImGui::Text("with %zu", o->with.size());
            item_tooltip("The scene's code makes it fall when it's shot to pieces, or when the scene's enemies are "
                                  "all beaten%s%s",
                                  o->with.empty() ? "" : ". With it, these fall or go: ", records(o->with).c_str());
        } else if (o->lead) {
            ImGui::Text("with %05x", o->lead);
            item_tooltip(o->falls ? "It falls when the object with record %05x does (its picture plays them together)"
                                           : "It goes when the object with record %05x falls",
                                  o->lead);
        }
        ImGui::TableNextColumn();
        char name[64];
        std::snprintf(name, sizeof name, "object_%s_%05x_%d",
                      o->scene >= 0 && o->scene < static_cast<int>(scenes.size()) ? scenes[static_cast<size_t>(o->scene)].name.c_str() : "",
                      so.record, l.state);
        sprites_png_buttons(shown, name, &o->palette);
        if (!o->play.empty()) {
            if (ImGui::Button("GIF out...")) {
                picture_play_ = o->play;
                picture_palette_ = o->palette;
                char gif[64];
                std::snprintf(gif, sizeof gif, "object_%s_%05x.gif",
                              o->scene >= 0 && o->scene < static_cast<int>(scenes.size()) ? scenes[static_cast<size_t>(o->scene)].name.c_str() : "",
                              so.record);
                ask_path(PathAction::ExportGif, "Write its play as a GIF that loops", work_dir() / gif);
            }
            item_tooltip("What Play shows: its states, then how it falls, at the game's 60 frames a second");
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// The enemy of the spawn step picked: what the game put in its slot as it
// came in, and from where in the program ROM. Those numbers can be changed
// there (PCB-compatible), for every enemy that reads them.
// The life of a spawn's enemy in the trace of its scene (traced_): by the
// moves it came in with; where the trace can't tell where those came from
// (the game worked the pointer out, or took it from RAM), the enemy the step
// sent in, as the timeline saw it come (Inspect::births()), in its slot then.
const SlotLife *App::traced_life(const SpawnStep &st) const {
    for (const SlotLife &l : traced_.lives)
        if (l.table == 0 && l.origin == st.moves) return &l;
    const std::vector<SlotTable> tables = doc_.inspect().slot_tables();
    if (tables.empty() || tables[0].stride == 0) return nullptr;
    const SlotTable &t = tables[0];
    for (auto b = timeline_.births().lower_bound(traced_.from); b != timeline_.births().end() && b->first < traced_.to; ++b)
        for (const Birth &x : b->second) {
            if (x.step != st.at || x.slot < t.base) continue;
            const int slot = static_cast<int>((x.slot - t.base) / t.stride);
            for (const SlotLife &l : traced_.lives)
                if (l.table == 0 && l.slot == slot && std::abs(l.first - b->first) <= 1) return &l;
        }
    return nullptr;
}

// The enemy picked, as the trace of its scene saw it: the way it went (each
// place it took, from where it came in), a numbered mark where each step of
// its moves began (its origin field took a value from another place in its
// moves) and a ring where it is in the frame shown.
void App::enemy_moves(int scene, const SceneInfo &sc, ImVec2 origin, float sx, float sy) {
    const SpawnStep *st = nullptr;
    for (const SpawnStep &x : sc.steps)
        if (x.at == hot_step_ && x.kind == SpawnStep::Kind::Spawn) st = &x;
    if (!st) return;
    if (traced_.scene != scene) {
        trace_scene(scene);
        return;
    }
    if (traced_.tracing) return;
    const SlotLife *life = traced_life(*st);
    const std::vector<SlotTable> tables = doc_.inspect().slot_tables();
    if (!life || tables.empty() || tables[0].x < 0 || tables[0].y < 0) return;
    const SlotTable &t = tables[0];
    const TracedField *fx = life->field(t.x), *fy = life->field(t.y);
    if (!fx || !fy) return;
    const auto whole = [](const TracedField::Change &c) {
        return static_cast<int>(static_cast<s16>(c.size == 4 ? c.value >> 16 : c.value));
    };
    // Its places in order: where x or y changed, once both are known.
    std::vector<std::pair<int, ImVec2>> path;
    size_t i = 0, j = 0;
    int x = 0, y = 0;
    bool has_x = false, has_y = false;
    while (i < fx->changes.size() || j < fy->changes.size()) {
        const int f = std::min(i < fx->changes.size() ? fx->changes[i].frame : INT_MAX,
                               j < fy->changes.size() ? fy->changes[j].frame : INT_MAX);
        for (; i < fx->changes.size() && fx->changes[i].frame == f; ++i, has_x = true) x = whole(fx->changes[i]);
        for (; j < fy->changes.size() && fy->changes[j].frame == f; ++j, has_y = true) y = whole(fy->changes[j]);
        if (has_x && has_y) path.push_back({f, ImVec2(origin.x + x * sx, origin.y + (y + st->screen_dy) * sy)});
    }
    if (path.empty()) return;
    const auto place = [&](int f) {
        auto it = std::upper_bound(path.begin(), path.end(), f, [](int v, const auto &p) { return v < p.first; });
        return it == path.begin() ? path.front().second : std::prev(it)->second;
    };
    ImDrawList *dl = ImGui::GetWindowDrawList();
    std::vector<ImVec2> line;
    for (const auto &p : path) line.push_back(p.second);
    dl->AddPolyline(line.data(), static_cast<int>(line.size()), IM_COL32(0, 0, 0, 170), 0, 3.5f * scale_);
    dl->AddPolyline(line.data(), static_cast<int>(line.size()), IM_COL32(120, 255, 140, 230), 0, 1.5f * scale_);

    // Its pictures along the way.
    MovesLook &ml = moves_look_;
    if (ml.revision != doc_.revision() || ml.scene != scene || ml.first != life->first || ml.slot != life->slot ||
        ml.to != traced_.to || ml.apart != moves_apart_) {
        ml.apart = moves_apart_;
        ml.revision = doc_.revision();
        ml.scene = scene;
        ml.first = life->first;
        ml.slot = life->slot;
        ml.to = traced_.to;
        ml.pics.clear();
        ml.ghosts.clear();
        std::vector<int> at;
        for (const int off : {t.x, t.y, t.frame, t.attr, t.attr >= 0 ? t.attr + 1 : -1})
            if (const TracedField *f = off >= 0 ? life->field(off) : nullptr)
                for (const TracedField::Change &c : f->changes) at.push_back(c.frame);
        std::sort(at.begin(), at.end());
        at.erase(std::unique(at.begin(), at.end()), at.end());
        const int end = (life->last >= 0 ? life->last : traced_.to) - life->first;
        // A picture every `apart` pixels of its way (Enemy moves' slider), or
        // more for a long way (200 pictures at most).
        float way = 0;
        for (size_t k = 1; k < path.size(); ++k)
            way += std::hypot((path[k].second.x - path[k - 1].second.x) / sx, (path[k].second.y - path[k - 1].second.y) / sy);
        const float apart = std::max(static_cast<float>(std::clamp(moves_apart_, 1, 1000)), way / 200.0f);
        std::map<u32, int> pic_of;
        const PenColour pen = pens();
        for (size_t k = 0; k < at.size(); ++k) {
            const TracedField::Change *cx = life->change_at(t.x, at[k]), *cy = life->change_at(t.y, at[k]);
            const TracedField::Change *fr = t.frame >= 0 ? life->change_at(t.frame, at[k]) : nullptr;
            if (!cx || !cy || !fr) continue;
            const TracedField::Change *aw = t.attr >= 0 ? life->change_at(t.attr, at[k]) : nullptr;
            const TracedField::Change *col = t.attr >= 0 ? life->change_at(t.attr + 1, at[k]) : nullptr;
            u32 attr = 0;
            if (aw) attr = aw->size == 1 ? aw->value << 8 : aw->size == 4 ? aw->value >> 16 : aw->value;
            if (col && col->size == 1 && (!aw || aw->size == 1 || col->frame >= aw->frame)) attr = (attr & 0xff00) | col->value;
            const u32 frame = (fr->size == 4 ? fr->value >> 16 : fr->value) & 0xffff;
            const u32 key = frame << 16 | (attr & 0xffff);
            auto pi = pic_of.find(key);
            if (pi == pic_of.end()) {
                MovesLook::Pic pic;
                pic.sp = sprites_picture(doc_, doc_.inspect().frame_sprites(frame, attr), pen);
                pic.tex = std::make_unique<Texture>();
                if (pic.sp.picture.w > 0 && pic.sp.picture.h > 0)
                    pic.tex->update(renderer_, pic.sp.picture.w, pic.sp.picture.h, pic.sp.picture.px.data());
                pi = pic_of.emplace(key, static_cast<int>(ml.pics.size())).first;
                ml.pics.push_back(std::move(pic));
            }
            const int gx = whole(*cx), gy = whole(*cy) + st->screen_dy;
            if (ml.ghosts.empty() || std::hypot(static_cast<float>(gx - ml.ghosts.back().x),
                                                static_cast<float>(gy - ml.ghosts.back().y)) >= apart)
                ml.ghosts.push_back({gx, gy, at[k], {}, 0});
            MovesLook::Ghost &g = ml.ghosts.back();
            const int next = k + 1 < at.size() ? at[k + 1] : std::max(end, at[k] + 1);
            const int frames = std::clamp(next - at[k], 1, 120);  // a long hold: two seconds of it
            if (!g.steps.empty() && g.steps.back().first == pi->second) g.steps.back().second += frames;
            else g.steps.push_back({pi->second, frames});
            g.total += frames;
        }
    }
    const int tick = static_cast<int>(ImGui::GetTime() * doc_.game().video().refresh_hz);
    const ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
    if (pio.DrawCallback_SetSamplerNearest) dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    for (const MovesLook::Ghost &g : ml.ghosts) {
        if (g.steps.empty()) continue;
        int tt = tick % std::max(g.total, 1);
        size_t k = 0;
        while (k + 1 < g.steps.size() && tt >= g.steps[k].second) tt -= g.steps[k++].second;
        const MovesLook::Pic &p = ml.pics[static_cast<size_t>(g.steps[k].first)];
        if (!*p.tex) continue;
        const ImVec2 a(origin.x + static_cast<float>(g.x + p.sp.x) * sx, origin.y + static_cast<float>(g.y + p.sp.y) * sy);
        const ImVec2 b(a.x + static_cast<float>(p.sp.picture.w) * sx, a.y + static_cast<float>(p.sp.picture.h) * sy);
        dl->AddImage(p.tex->id(), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 200));
    }
    if (pio.DrawCallback_SetSamplerLinear) dl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
    // Each step of its moves where it began.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool over = ImGui::IsItemHovered();
    std::string tip;
    if (const TracedField *mv = t.origin >= 0 ? life->field(t.origin) : nullptr) {
        u32 before = 0;
        int k = 0;
        std::vector<ImVec2> marks;  // where each began: those at one place stacked under the first
        for (const TracedField::Change &c : mv->changes) {
            if (!c.rom || c.rom == before) continue;
            before = c.rom;
            ++k;
            const ImVec2 at = place(c.frame);
            const float r = 5.5f * scale_;
            int same = 0;
            for (const ImVec2 &m : marks) same += std::fabs(m.x - at.x) < 3 && std::fabs(m.y - at.y) < 3;
            marks.push_back(at);
            const ImVec2 p(at.x, at.y + static_cast<float>(same) * (2 * r + 3 * scale_));
            if (same) dl->AddLine(at, p, IM_COL32(0, 0, 0, 200), 2.0f * scale_);
            dl->AddCircleFilled(p, r + 1.5f * scale_, IM_COL32(0, 0, 0, 220));
            dl->AddCircleFilled(p, r, IM_COL32(60, 170, 80, 255));
            char n[12];
            std::snprintf(n, sizeof n, "%d", k);
            const ImVec2 ts = ImGui::CalcTextSize(n);
            dl->AddText(ImVec2(p.x - ts.x / 2, p.y - ts.y / 2), IM_COL32(255, 255, 255, 255), n);
            if (over && std::fabs(mouse.x - p.x) <= r && std::fabs(mouse.y - p.y) <= r) {
                char b[128];
                std::snprintf(b, sizeof b, "move %d: %02x, from %05x\n%d frames after it came in (frame %d)", k, c.value & 0xff,
                              c.rom, c.frame, life->first + c.frame);
                tip = b;
            }
        }
    }
    // Where it is now.
    const int now = timeline_.current() - 1 - life->first;
    if (now >= 0 && (life->last < 0 || now <= life->last - life->first)) {
        const ImVec2 p = place(now);
        dl->AddCircle(p, 9.0f * scale_, IM_COL32(0, 0, 0, 220), 0, 4.0f * scale_);
        dl->AddCircle(p, 9.0f * scale_, IM_COL32(255, 230, 60, 255), 0, 2.0f * scale_);
    }
    if (!tip.empty()) ImGui::SetTooltip("%s", tip.c_str());
}

// The sprites of an enemy on screen, as the sprite list has them: each of
// its frame's, the one nearest where it should be with the same tiles.
std::vector<SpriteInfo> App::screen_sprites_of(const LivePicture &e) const {
    std::vector<SpriteInfo> out;
    for (const SpriteInfo &part : e.parts) {
        const SpriteInfo *best = nullptr;
        int best_d = 33;
        for (const SpriteInfo &s : sprites_) {
            if (s.bank != part.bank || s.tiles != part.tiles) continue;
            const int d = std::abs(s.x - part.x) + std::abs(s.y - part.y);
            if (d < best_d && std::none_of(out.begin(), out.end(), [&](const SpriteInfo &o) { return o.index == s.index; })) {
                best = &s;
                best_d = d;
            }
        }
        if (best) out.push_back(*best);
    }
    return out;
}

// What an enemy type looks like, where it's known without playing for it:
// as the Database's scan saw it, else as the trace of a scene saw one come
// in.
std::vector<SpriteInfo> App::type_look(int type) const {
    for (const CatalogEntry &e : catalog_.entries)
        if (e.table == 0 && e.type == type && !e.animation.empty()) {
            std::vector<SpriteInfo> parts = doc_.inspect().frame_sprites(e.animation.front().frame, e.animation.front().attr);
            if (!parts.empty()) return parts;
        }
    if (traced_.tracing) return {};
    for (const SlotLife &l : traced_.lives) {
        if (l.table != 0 || l.type != type) continue;
        const TracedField *f = l.field(0x08);
        if (!f) continue;
        u32 attr = 0;
        const TracedField *attr_w = l.field(0x06), *colour = l.field(0x07);
        if (attr_w) attr = attr_w->size == 2 ? attr_w->value : attr_w->value << 8;
        if (colour && (!attr_w || attr_w->size == 1)) attr |= colour->value;
        std::vector<SpriteInfo> parts = doc_.inspect().frame_sprites(f->value, attr);
        if (!parts.empty()) return parts;
    }
    return {};
}

// The tooltip of what stands for an enemy type by its number: its picture
// where it's known, and how to have it where it isn't.
void App::enemy_tooltip(int type, const char *text) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    if (!ImGui::BeginTooltipEx(ImGuiTooltipFlags_OverridePrevious, ImGuiWindowFlags_None)) return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 60);
    const std::vector<SpriteInfo> parts = type_look(type);
    if (!parts.empty()) {
        sprites_preview(parts, 2.0f, &type_tex_);
        for (const CatalogEntry &e : catalog_.entries)
            if (e.table == 0 && e.type == type) {
                if (e.hits == 1) ImGui::Text("enemy %02x: 1 hit, %d points", type, e.points);
                else if (e.hits > 1) ImGui::Text("enemy %02x: %d hits, %d points", type, e.hits, e.points);
                else ImGui::Text("enemy %02x", type);
                break;
            }
    } else {
        ImGui::TextDisabled("Enemy %02x's picture isn't known yet: scan in Windows > Database to see it here.", type);
    }
    if (text) ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// Opens a spawn's enemy in the sprite editor (its sprites the group): as
// it is on screen now, else its first frame as the trace of the scene saw
// it come in; failing those, an enemy of its type (on screen, in the trace,
// in the Database). With no trace of the scene yet, it's traced first.
void App::open_spawn_sprites(int scene, const SpawnStep &st) {
    open_after_trace_ = 0;
    const int type = static_cast<int>(st.type.value);
    const bool traced = traced_.scene == scene && !traced_.tracing;
    std::vector<SpriteInfo> parts;
    bool live = false;
    const std::vector<LivePicture> on_screen = catching_up() ? std::vector<LivePicture>{} : doc_.inspect().enemy_pictures();
    auto from_screen = [&](bool same_step) {
        for (const LivePicture &e : on_screen) {
            if (same_step ? timeline_.spawn_step(e.slot, timeline_.current() - 1) != st.at : e.type != type) continue;
            parts = screen_sprites_of(e);
            if (!parts.empty()) return live = true;
        }
        return false;
    };
    auto look_of = [&](const SlotLife *life) {
        const TracedField *f = life ? life->field(0x08) : nullptr;
        if (!f) return false;
        u32 attr = 0;
        const TracedField *attr_w = life->field(0x06), *colour = life->field(0x07);
        if (attr_w) attr = attr_w->size == 2 ? attr_w->value : attr_w->value << 8;
        if (colour && (!attr_w || attr_w->size == 1)) attr |= colour->value;
        parts = doc_.inspect().frame_sprites(f->value, attr);
        return !parts.empty();
    };
    auto of_type = [&]() -> const SlotLife * {
        for (const SlotLife &l : traced_.lives)
            if (l.table == 0 && l.type == type) return &l;
        return nullptr;
    };
    bool found = from_screen(true) || (traced && look_of(traced_life(st))) || from_screen(false) || (traced && look_of(of_type()));
    if (!found)
        for (const CatalogEntry &e : catalog_.entries)
            if (e.table == 0 && e.type == type && !e.animation.empty()) {
                parts = doc_.inspect().frame_sprites(e.animation.front().frame, e.animation.front().attr);
                if ((found = !parts.empty())) break;
            }
    if (!found) {
        if (traced) {
            message("Its look isn't known: play to where it comes in, or scan the Database.");
        } else {
            if (traced_.scene != scene || !traced_.tracing) trace_scene(scene);
            open_after_trace_ = st.at;
            message("Tracing the scene for its look...");
        }
        return;
    }
    // Not the sprites on screen: no index of the sprite list.
    if (!live)
        for (size_t k = 0; k < parts.size(); ++k) parts[k].index = -1 - static_cast<int>(k);
    look_step_ = st.at;
    look_ = parts;
    // In the editor, but the Scenes window stays in front: the Enemy window
    // shows it.
    const bool focus = focus_editor_;
    pick_sprite(parts.front(), false);
    focus_editor_ = focus;
    sprite_group_ = parts;
    if (live) {
        std::sort(sprite_group_.begin(), sprite_group_.end(), [](const SpriteInfo &a, const SpriteInfo &b) { return a.index < b.index; });
        scroll_to_sprite_ = true;
    }
}

void App::enemy_window() {
    Inspect &ins = doc_.inspect();
    const std::vector<SceneInfo> &scenes = ins.scenes();
    if (scenes.empty() || ins.slot_tables().empty()) return;
    ImGui::SetNextWindowPos(ImVec2(984 * scale_, 590 * scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(608 * scale_, 420 * scale_), ImGuiCond_FirstUseEver);
    // Not while a drag on the game goes on: that would end it.
    if (focus_enemy_ && !drag_) {
        ImGui::SetNextWindowFocus();
        focus_enemy_ = false;
    }
    if (!ImGui::Begin("Enemy", &show_enemy_)) {
        ImGui::End();
        return;
    }
    const GameState g = ins.game_state();
    const int scene = scene_pick_ >= 0 && scene_pick_ < static_cast<int>(scenes.size()) ? scene_pick_ : g.scene;
    const SpawnStep *step = nullptr;
    if (scene >= 0)
        for (const SpawnStep &st : scenes[static_cast<size_t>(scene)].steps)
            if (st.at == hot_step_ && st.kind == SpawnStep::Kind::Spawn) step = &st;
    if (!step) {
        ImGui::TextDisabled("Pick an enemy: a spawn in the Enemies tab, or its mark on the game.");
        ImGui::End();
        return;
    }
    if (traced_.scene != scene) trace_scene(scene);
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    ImGui::Text("%s: enemy %02x, its moves at %05x", sc.name.c_str(), step->type.value, step->moves);
    ImGui::SameLine();
    if (ImGui::SmallButton(traced_.stale ? "Trace again (the ROM changed)" : "Trace again")) trace_scene(scene);
    item_tooltip("Runs the scene's frames of the timeline again, watching what the game puts in its enemies.");
    // What it looks like (open_spawn_sprites()), till the trace has it.
    if (look_step_ == step->at && !look_.empty() && (traced_.tracing || !traced_life(*step))) sprites_preview(look_, 2.0f);
    if (traced_.tracing) {
        if (trace_job_)
            ImGui::TextDisabled("Tracing the scene's frames (%d to %d) on a copy of the game...", traced_.from, traced_.to - 1);
        else
            ImGui::TextDisabled("Tracing the scene's frames once the game has run again to the frame...");
        ImGui::End();
        return;
    }
    if (traced_.lives.empty() && traced_.from == traced_.to) {
        ImGui::TextWrapped("%s isn't on the timeline yet: play to it (or set New games begin at), then trace again.", sc.name.c_str());
        ImGui::End();
        return;
    }
    const SlotLife *life = traced_life(*step);
    if (!life) {
        ImGui::TextWrapped("It didn't come in over the frames traced (%d to %d).", traced_.from, traced_.to - 1);
        ImGui::End();
        return;
    }

    // As it looked when it came in.
    const TracedField *frame = life->field(0x08), *attr_w = life->field(0x06), *colour = life->field(0x07);
    u32 attr = 0;
    if (attr_w) attr = attr_w->size == 2 ? attr_w->value : attr_w->value << 8;
    if (colour && (!attr_w || attr_w->size == 1)) attr |= colour->value;
    ImGui::BeginGroup();
    if (frame) {
        if (!life_animation(*life, scene, 2.0f)) frame_preview(frame->value, attr, 2.0f);
        char name[64];
        std::snprintf(name, sizeof name, "%s-frame-%04x", session_.set.def->name, frame->value);
        sprites_png_buttons(doc_.inspect().frame_sprites(frame->value, attr), name);
    }
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::Text("Slot %d, came in at frame %d", life->slot, life->first);
    ImGui::SameLine();
    if (ImGui::SmallButton("go")) {
        go_to(life->first + 1);
        tl_show_now_ = true;
    }
    if (life->last >= 0) ImGui::Text("gone at frame %d (%d frames later)", life->last, life->last - life->first);
    else ImGui::TextUnformatted("still on when the scene ended");
    if (!life->points.empty()) {
        ImGui::Text("gave %d points, %d frames in", points_of(*life), life->points.front().first);
        item_tooltip("To the player who shot it down: its points (+40 in Its numbers).");
    }
    ImGui::Checkbox("Only what the ROM sets", &rom_fields_only_);
    ImGui::EndGroup();

    // What it fired and left: the lives of other tables it put in their slots.
    const std::vector<int> left = left_by(static_cast<int>(life - traced_.lives.data()), scene);
    if (ImGui::BeginTabBar("enemy")) {
        if (ImGui::BeginTabItem("Its numbers")) {
            traced_fields("fields", *life, scene, 0);
            ImGui::EndTabItem();
        }
        char label[64];
        std::snprintf(label, sizeof label, "What it fires and leaves (%zu)###fired", left.size());
        if (ImGui::BeginTabItem(label)) {
            left_tab(*life, left, scene);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

// Life `l`'s field at `offset` as one row (nullopt: not written). A long
// the game writes in halves is one row: it came from the ROM if both halves
// came from there, side by side.
std::optional<TracedField> App::traced_row(const SlotLife &l, int offset) {
    const TracedField *hi = l.field(offset);
    if (!hi) return std::nullopt;
    TracedField f = *hi;
    const TracedField *lo = l.field(offset + 2);
    if (doc_.inspect().slot_field(l.table, offset).size != 4 || !lo || hi->size != 2 || lo->size != 2) return f;
    f.size = 4;
    f.value = hi->value << 16 | lo->value;
    f.immediate = hi->immediate || lo->immediate;
    f.later.insert(lo->later.begin(), lo->later.end());
    f.found = hi->found && lo->found && hi->rom + 2 == lo->rom;
    return f;
}

// The spawn a life is of: its moves (an enemy's), or the moves of what
// fired it.
u32 App::spawn_of_life(const SlotLife &l) const {
    if (l.table == 0 || l.parent < 0 || l.parent >= static_cast<int>(traced_.lives.size())) return l.origin;
    return traced_.lives[static_cast<size_t>(l.parent)].origin;
}

// An enemy the scene's script sent: its type is one of the script's.
bool App::scripted(const SlotLife &l, int scene) {
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    const TracedField *type = l.field(0);
    if (l.table != 0 || !type || !type->found || scene < 0 || scene >= static_cast<int>(scenes.size())) return false;
    for (const SpawnStep &st : scenes[static_cast<size_t>(scene)].steps)
        if (st.kind == SpawnStep::Kind::Spawn && st.type.address == type->rom) return true;
    return false;
}

// What life `i` fired and left (as the trace tells, SlotLife::parent): in
// other tables than its own (its own: a setup putting one after another),
// but not what the script sent.
std::vector<int> App::left_by(int i, int scene) {
    std::vector<int> out;
    if (i < 0 || i >= static_cast<int>(traced_.lives.size())) return out;
    const SlotLife &p = traced_.lives[static_cast<size_t>(i)];
    for (size_t k = 0; k < traced_.lives.size(); ++k) {
        const SlotLife &l = traced_.lives[k];
        if (l.parent == i && l.table != p.table && !scripted(l, scene)) out.push_back(static_cast<int>(k));
    }
    return out;
}

// A traced life's fields as a table: each value and where in the ROM it
// came from (edited there).
void App::traced_fields(const char *id, const SlotLife &shown, int scene, float height) {
    Inspect &ins = doc_.inspect();
    const std::span<const u8> rom = doc_.region("maincpu");
    auto rom_value = [&](u32 at, int size) {
        if (at + static_cast<u32>(size) > rom.size()) return 0;
        u32 v = 0;
        for (int i = 0; i < size; ++i) v = v << 8 | rom[at + static_cast<u32>(i)];
        return size == 1 ? static_cast<int>(v) : size == 2 ? static_cast<int>(static_cast<s16>(v)) : static_cast<int>(v);
    };
    const std::vector<SlotTable> tables = ins.slot_tables();
    const SlotTable *table =
        shown.table >= 0 && shown.table < static_cast<int>(tables.size()) ? &tables[static_cast<size_t>(shown.table)] : nullptr;
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable(id, 5, flags, ImVec2(0, height))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Field");
    ImGui::TableSetupColumn("What", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 80 * scale_);
    ImGui::TableSetupColumn("From");
    ImGui::TableSetupColumn("Shared");
    ImGui::TableHeadersRow();
    for (const TracedField &half : shown.fields) {
        // The low half of a long has its row with the high one.
        if (half.offset >= 2)
            if (const std::optional<TracedField> hi = traced_row(shown, half.offset - 2); hi && hi->size == 4) continue;
        const SlotField what = ins.slot_field(shown.table, half.offset);
        const TracedField f = *traced_row(shown, half.offset);
        if (rom_fields_only_ && !f.found) continue;
        ImGui::TableNextRow();
        ImGui::PushID(f.offset);
        // Text cells line up with the input fields of the row.
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("+%02x", f.offset);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        if (what.name) {
            ImGui::TextUnformatted(what.name);
            if (what.about) item_tooltip("%s", what.about);
        } else {
            ImGui::TextDisabled("not known");
            item_tooltip("What the game keeps here isn't worked out yet.");
        }
        ImGui::TableNextColumn();
        if (f.found && f.offset == 0 && f.size == 1 && table && table->type_step > 1) {
            // A type that indexes a table: only its types, or the game reads
            // a handler that isn't there.
            const RomValue v{f.rom, 1, rom_value(f.rom, 1)};
            char now[8];
            std::snprintf(now, sizeof now, "%02X", v.value);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##type", now)) {
                for (int ty = table->type_step; ty < table->types; ty += table->type_step) {
                    char item[8];
                    std::snprintf(item, sizeof item, "%02X", ty);
                    if (ImGui::Selectable(item, ty == v.value) && ty != v.value) set_rom(v, ty, scene);
                }
                ImGui::EndCombo();
            }
        } else if (f.found) {
            const RomValue v{f.rom, f.size, rom_value(f.rom, f.size)};
            int n = 0;
            if (field_input("##v", v, what.shown, &n)) set_rom(v, n, scene);
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(field_text(f.value, f.size, what.shown).c_str());
        }
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        if (f.found) {
            ImGui::Text(f.immediate ? "code %05x" : "ROM %05x", f.rom);
            item_tooltip(f.immediate ? "An instruction's operand: everything that runs it gets this value."
                                              : "A table, a list or the enemy's moves in the program ROM.");
        } else {
            ImGui::TextDisabled("worked out");
            item_tooltip("The game worked it out (or copied it from RAM): no one place in the ROM holds it.");
        }
        if (!f.later.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("+%zu", f.later.size());
            if (ImGui::BeginItemTooltip()) {
                ImGui::TextUnformatted("Later in its life, it took values from:");
                for (const auto &[at, when] : f.later) ImGui::Text("%05x, %d frames in", at, when);
                ImGui::EndTooltip();
            }
        }
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        if (f.found) {
            // Spawns of the scene (by their moves) whose same field came from the same place.
            std::vector<u32> owners;
            for (const SlotLife &l : traced_.lives) {
                if (l.table != shown.table) continue;
                const std::optional<TracedField> o = traced_row(l, f.offset);
                const u32 owner = spawn_of_life(l);
                if (o && o->found && o->rom == f.rom && std::find(owners.begin(), owners.end(), owner) == owners.end())
                    owners.push_back(owner);
            }
            if (owners.size() > 1) {
                ImGui::Text("x%zu", owners.size());
                item_tooltip("%zu spawns of this scene read it: a change changes them all (and maybe more elsewhere).",
                                      owners.size());
            }
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// What a traced life fired and left (`left`, left_by()): how many of each,
// when, the move it ran each time, the points each gave; a row picks one
// (fired_pick_) for its look and numbers under it.
void App::left_tab(const SlotLife &life, const std::vector<int> &left, int scene) {
    if (left.empty()) {
        ImGui::TextWrapped("Nothing came from it (fired, thrown or dropped) over the frames traced.");
        return;
    }
    if (std::find(left.begin(), left.end(), fired_pick_) == left.end()) fired_pick_ = left.front();
    Inspect &ins = doc_.inspect();
    const std::vector<SlotTable> tables = ins.slot_tables();
    const std::span<const u8> rom = doc_.region("maincpu");
    auto name_of = [&](const SlotLife &l) {
        return l.table >= 0 && l.table < static_cast<int>(tables.size()) ? tables[static_cast<size_t>(l.table)].name
                                                                          : std::string("?");
    };
    // By what (table and type): how many, and the frames between them.
    std::map<std::pair<int, int>, std::vector<int>> kinds;
    for (int i : left) {
        const SlotLife &l = traced_.lives[static_cast<size_t>(i)];
        kinds[{l.table, l.type}].push_back(l.first - life.first);
    }
    for (const auto &[kind, when] : kinds) {
        const std::string table = kind.first < static_cast<int>(tables.size()) ? tables[static_cast<size_t>(kind.first)].name : "?";
        char buf[96];
        std::snprintf(buf, sizeof buf, "%zu x %s %02x: first %d frames in", when.size(), table.c_str(), kind.second, when.front());
        std::string line = buf;
        if (when.size() > 1) {
            int lo = INT32_MAX, hi = 0;
            for (size_t k = 1; k < when.size(); ++k) {
                lo = std::min(lo, when[k] - when[k - 1]);
                hi = std::max(hi, when[k] - when[k - 1]);
            }
            std::snprintf(buf, sizeof buf, lo == hi ? ", then every %d" : ", then every %d to %d", lo, hi);
            line += buf;
        }
        ImGui::TextUnformatted(line.c_str());
    }
    item_tooltip("When it fires is up to its moves (the move on each row) and, for a bullet list, the waits "
                          "in it (+33 in Its numbers).");
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    const float rows = std::min<float>(static_cast<float>(left.size()), 5.0f) + 1.2f;
    if (ImGui::BeginTable("left", 5, flags, ImVec2(0, rows * ImGui::GetFrameHeightWithSpacing()))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("In");
        ImGui::TableSetupColumn("What", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Its move then");
        ImGui::TableSetupColumn("Gone");
        ImGui::TableSetupColumn("Points");
        ImGui::TableHeadersRow();
        for (int i : left) {
            const SlotLife &l = traced_.lives[static_cast<size_t>(i)];
            ImGui::TableNextRow();
            ImGui::PushID(i);
            ImGui::TableNextColumn();
            char in[24];
            std::snprintf(in, sizeof in, "+%d", l.first - life.first);
            if (ImGui::Selectable(in, fired_pick_ == i, ImGuiSelectableFlags_SpanAllColumns)) fired_pick_ = i;
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                go_to(l.first + 1);
                tl_show_now_ = true;
            }
            item_tooltip("Frame %d: %d frames after it came in. Double-click: go there.", l.first, l.first - life.first);
            ImGui::TableNextColumn();
            ImGui::Text("%s %02x (slot %d)", name_of(l).c_str(), l.type, l.slot);
            if (l.made_at)
                item_tooltip("The routine that put it in was called from just before %06X (where it returns to).",
                                      l.made_at);
            ImGui::TableNextColumn();
            if (l.parent_move && l.parent_move < rom.size()) {
                ImGui::Text("%02x at %05x", rom[l.parent_move], l.parent_move);
                item_tooltip("The command of its moves it was running (as the ROM has it now).");
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::TableNextColumn();
            if (l.last >= 0) ImGui::Text("%d frames later", l.last - l.first);
            else ImGui::TextDisabled("still on");
            ImGui::TableNextColumn();
            if (!l.points.empty()) {
                ImGui::Text("%d", points_of(l));
                item_tooltip("Given to a player %d frames after it came (shot down, or picked up): its "
                                      "points (+40).", l.points.front().first);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (fired_pick_ < 0) return;
    const SlotLife &c = traced_.lives[static_cast<size_t>(fired_pick_)];
    const TracedField *cf = c.field(0x08), *ca = c.field(0x06), *cc = c.field(0x07);
    u32 cattr = 0;
    if (ca) cattr = ca->size == 2 ? ca->value : ca->value << 8;
    if (cc && (!ca || ca->size == 1)) cattr |= cc->value;
    if (cf) sprites_preview(ins.frame_sprites(cf->value, cattr), 2.0f, &fired_tex_);
    traced_fields("left fields", c, scene, 0);
}

// ---------------------------------------------------------------------------
// Sounds: what the sound program has, played on a sound board of its own.
// ---------------------------------------------------------------------------

void App::stop_sound() {
    sound_test_.reset();
    playing_code_ = playing_sample_ = -1;
    if (test_audio_) SDL_ClearAudioStream(test_audio_);
}

void App::play_sound(int code) {
    stop_sound();
    if (!audio_) return;
    sound_test_ = doc_.inspect().sound_test();
    if (!sound_test_) return;
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 1, sound_test_->rate()};
    if (!test_audio_) {
        test_audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (test_audio_) SDL_ResumeAudioStreamDevice(test_audio_);
    } else {
        SDL_SetAudioStreamFormat(test_audio_, &spec, nullptr);
    }
    if (!test_audio_) {
        sound_test_.reset();
        return;
    }
    sound_test_->play(code);
    playing_code_ = code;
}

void App::play_sample(int number) {
    stop_sound();
    if (!audio_) return;
    int rate = 0;
    const std::vector<s16> a = doc_.inspect().sample_audio(number, rate);
    if (a.empty() || rate <= 0) return;
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 1, rate};
    if (!test_audio_) {
        test_audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (test_audio_) SDL_ResumeAudioStreamDevice(test_audio_);
    } else {
        SDL_SetAudioStreamFormat(test_audio_, &spec, nullptr);
    }
    if (!test_audio_) return;
    SDL_PutAudioStreamData(test_audio_, a.data(), static_cast<int>(a.size() * sizeof(s16)));
    playing_sample_ = number;
}

// Each frame: a quarter of a second of the sound playing kept queued; a
// sample is done when its stream has played out.
void App::feed_sound() {
    if (!test_audio_) return;
    if (playing_sample_ >= 0 && SDL_GetAudioStreamQueued(test_audio_) == 0) playing_sample_ = -1;
    if (!sound_test_) return;
    const int target = sound_test_->rate() / 4 * static_cast<int>(sizeof(s16));
    for (int i = 0; i < 8 && SDL_GetAudioStreamQueued(test_audio_) < target; ++i) {
        sound_test_->run(1.0 / 30);
        std::vector<s16> &a = sound_test_->audio();
        SDL_PutAudioStreamData(test_audio_, a.data(), static_cast<int>(a.size() * sizeof(s16)));
        a.clear();
    }
}

// The smallest that holds it.
const RamName *ram_name_of(const std::vector<RamName> &names, u32 address) {
    const RamName *best = nullptr;
    for (const RamName &n : names)
        if (address >= n.address && address < n.address + static_cast<u32>(n.size) && (!best || n.size < best->size)) best = &n;
    return best;
}

void App::ram_input(u32 address, const std::vector<RamName> &names, const char *about) {
    const RamView ram = doc_.inspect().work_ram();
    const RamName *name = ram_name_of(names, address);
    const bool number = name && name->number && name->size == 1;
    u8 v = ram.byte(address);
    const int f = timeline_.current();
    const auto at = timeline_.pokes().find(f);
    const bool poked = at != timeline_.pokes().end() && at->second.count(address);
    ImGui::PushID(static_cast<int>(address));
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("000").x + ImGui::GetStyle().FramePadding.x * 2);
    if (poked) ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(150, 90, 20, 255));
    ImGui::InputScalar("##ram", ImGuiDataType_U8, &v, nullptr, nullptr, number ? "%u" : "%02x",
                       number ? ImGuiInputTextFlags_CharsDecimal : ImGuiInputTextFlags_CharsHexadecimal);
    if (poked) ImGui::PopStyleColor();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        timeline_.poke(f, address, v);
        traced_.stale = true;
    }
    if (poked && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        timeline_.unpoke(f, address);
        traced_.stale = true;
    }
    if (ImGui::BeginItemTooltip()) {
        ImGui::Text("%05x: %s", address, about ? about : name ? name->name : "work RAM");
        if (name && *name->about) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
            ImGui::TextUnformatted(name->about);
            ImGui::PopTextWrapPos();
        }
        ImGui::TextDisabled("As the game has it at frame %d. Type a value: it is written as the game gets to this frame,\n"
                            "each time it runs here, and the game runs on with it (saved with the timeline).%s",
                            f, poked ? "\nOrange: written here. Right-click: take the write away." : "");
        ImGui::EndTooltip();
    }
    ImGui::PopID();
}

// The main CPU's work RAM as the game has it now, 16 bytes a row, the
// places the board knows tinted (their names in a tooltip). A byte picked
// takes a value as the timeline's writes do (ram_input()): orange where
// one is written at this frame.
void App::memory_window() {
    ImGui::SetNextWindowSize(ImVec2(560 * scale_, 480 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Memory", &show_memory_)) {
        ImGui::End();
        return;
    }
    const RamView ram = doc_.inspect().work_ram();
    if (ram.words.empty()) {
        ImGui::TextDisabled("This board doesn't show its work RAM.");
        ImGui::End();
        return;
    }
    const std::vector<RamName> names = doc_.inspect().ram_names();
    const u32 base = ram.base, size = static_cast<u32>(ram.words.size() * 2);
    const int f = timeline_.current();
    const auto now = timeline_.pokes().find(f);
    const auto poked = [&](u32 a) { return now != timeline_.pokes().end() && now->second.count(a); };

    // Go to an address, or a place by name.
    static char go[16] = "";
    ImGui::SetNextItemWidth(70 * scale_);
    if (ImGui::InputTextWithHint("##go", "address", go, sizeof go,
                                 ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_EnterReturnsTrue)) {
        const u32 a = static_cast<u32>(std::strtoul(go, nullptr, 16));
        if (a >= base && a < base + size) memory_go_ = memory_pick_ = a;
    }
    item_tooltip("Hex; Enter goes there.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220 * scale_);
    const RamName *picked_name = ram_name_of(names, memory_pick_);
    if (ImGui::BeginCombo("##names", picked_name ? picked_name->name : "places the game keeps...")) {
        for (const RamName &n : names) {
            char label[96];
            std::snprintf(label, sizeof label, "%05x  %s", n.address, n.name);
            if (ImGui::Selectable(label, picked_name == &n)) memory_go_ = memory_pick_ = n.address;
            if (*n.about) item_tooltip("%s", n.about);
        }
        ImGui::EndCombo();
    }
    // The byte picked, to type in.
    if (memory_pick_ >= base && memory_pick_ < base + size) {
        ImGui::SameLine();
        ImGui::Text("%05x", memory_pick_);
        ImGui::SameLine();
        ram_input(memory_pick_, names);
        if (picked_name) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", picked_name->name);
        }
    }
    // The writes on the timeline.
    size_t writes = 0;
    for (const auto &[frame, list] : timeline_.pokes()) writes += list.size();
    if (writes && ImGui::TreeNode("writes", "Writes on the timeline (%zu)", writes)) {
        std::optional<std::pair<int, u32>> drop;
        for (const auto &[frame, list] : timeline_.pokes())
            for (const auto &[a, v] : list) {
                ImGui::PushID(frame * 131 + static_cast<int>(a));
                const RamName *n = ram_name_of(names, a);
                char label[96];
                std::snprintf(label, sizeof label, "frame %d", frame);
                if (ImGui::TextLink(label)) {
                    go_to(frame);
                    memory_go_ = memory_pick_ = a;
                }
                item_tooltip("Go there");
                ImGui::SameLine();
                ImGui::Text("%05x = %02x (%u)  %s", a, v, v, n ? n->name : "");
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) drop = {frame, a};
                item_tooltip("Take the write away");
                ImGui::PopID();
            }
        if (drop) {
            timeline_.unpoke(drop->first, drop->second);
            traced_.stale = true;
        }
        ImGui::TreePop();
    }

    // The bytes.
    const ImU32 tints[] = {IM_COL32(70, 110, 170, 90), IM_COL32(70, 150, 90, 90), IM_COL32(150, 110, 60, 90)};
    if (ImGui::BeginChild("bytes", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        const float ch = ImGui::CalcTextSize("0").x, row_h = ImGui::GetTextLineHeightWithSpacing();
        const int rows = static_cast<int>(size / 16);
        if (memory_go_) {
            ImGui::SetScrollY(static_cast<float>((memory_go_ - base) / 16) * row_h - ImGui::GetWindowHeight() * 0.3f);
            memory_go_ = 0;
        }
        ImDrawList *dl = ImGui::GetWindowDrawList();
        ImGuiListClipper clip;
        clip.Begin(rows, row_h);
        while (clip.Step())
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r) {
                const u32 row = base + static_cast<u32>(r) * 16;
                ImGui::TextDisabled("%05x", row);
                for (int i = 0; i < 16; ++i) {
                    const u32 a = row + static_cast<u32>(i);
                    ImGui::SameLine(ch * (7 + i * 3 + (i >= 8 ? 1 : 0)));
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const ImVec2 q(p.x + ch * 2, p.y + ImGui::GetTextLineHeight());
                    const RamName *n = ram_name_of(names, a);
                    if (n && n->size < 0x100)
                        dl->AddRectFilled(p, q, tints[static_cast<size_t>(&*n - names.data()) % 3]);
                    if (poked(a)) dl->AddRectFilled(p, q, IM_COL32(200, 120, 20, 200));
                    if (a == memory_pick_) dl->AddRect(ImVec2(p.x - 1, p.y), ImVec2(q.x + 1, q.y), IM_COL32(255, 255, 255, 230));
                    const u8 v = ram.byte(a);
                    if (v) ImGui::Text("%02x", v);
                    else ImGui::TextDisabled("00");
                    if (ImGui::IsItemHovered()) {
                        if (n) ImGui::SetTooltip("%05x = %02x (%u)\n%s%s%s", a, v, v, n->name, *n->about ? "\n" : "", n->about);
                        else ImGui::SetTooltip("%05x = %02x (%u)", a, v, v);
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) memory_pick_ = a;
                    }
                }
                // As text.
                ImGui::SameLine(ch * (7 + 16 * 3 + 2));
                char text[17];
                for (int i = 0; i < 16; ++i) {
                    const u8 v = ram.byte(row + static_cast<u32>(i));
                    text[i] = v >= 0x20 && v < 0x7f ? static_cast<char>(v) : '.';
                }
                text[16] = 0;
                ImGui::TextDisabled("%s", text);
            }
    }
    ImGui::EndChild();
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Attract: the attract mode's demos (with recording one) and screens
// ---------------------------------------------------------------------------

namespace {
constexpr const char *kDifficulties[] = {"Easy", "Normal", "Hard", "Very hard"};

// A demo's data: its frames, (input, frames) words to the input ffff.
int demo_frames(const std::vector<u8> &data) {
    int frames = 0;
    for (size_t i = 0; i + 4 <= data.size() && !(data[i] == 0xff && data[i + 1] == 0xff); i += 4)
        frames += data[i + 2] << 8 | data[i + 3];
    return frames;
}
}  // namespace

void App::attract_window() {
    if (!ImGui::Begin("Flow", &show_attract_)) {
        ImGui::End();
        return;
    }
    Inspect &in = doc_.inspect();
    if (attract_revision_ != doc_.revision()) {
        attract_revision_ = doc_.revision();
        demos_ = in.demos();
        attract_ = in.attract();
        flow_ = in.game_flow();
    }
    if (demos_.empty() && attract_.steps.empty() && !flow_) {
        ImGui::TextWrapped("The game's flow is known for Blood Bros. for now.");
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("attract")) {
        if (ImGui::BeginTabItem("Sequence")) {
            screens_tab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Demos")) {
            demos_tab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void App::demos_tab() {
    Inspect &in = doc_.inspect();
    const std::vector<SceneInfo> &scenes = in.scenes();
    const auto scene_name = [&](int sc) {
        return sc >= 0 && sc < static_cast<int>(scenes.size()) ? scenes[static_cast<size_t>(sc)].name : std::string("?");
    };
    const double hz = doc_.game().video().refresh_hz;
    std::vector<DemoEdit> list;
    for (const DemoInfo &d : demos_) list.push_back({d.scene, d.difficulty, d.data, {}});
    ImGui::TextWrapped("Each time round the attract mode the next one plays: the controls recorded for it, both players', "
                       "the game set as for every demo (two players with 3 lives, the random numbers from the same seed) "
                       "and at its own difficulty.");
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    const float list_h = std::clamp(ImGui::GetFrameHeightWithSpacing() * (static_cast<float>(demos_.size()) + 1.5f),
                                    ImGui::GetFrameHeightWithSpacing() * 3, ImGui::GetContentRegionAvail().y * 0.5f);
    std::optional<std::pair<std::vector<DemoEdit>, std::string>> change;
    if (ImGui::BeginTable("demos", 5, flags, ImVec2(0, list_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("Scene");
        ImGui::TableSetupColumn("Difficulty");
        ImGui::TableSetupColumn("Length");
        ImGui::TableSetupColumn("Controls", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (size_t k = 0; k < demos_.size(); ++k) {
            const DemoInfo &d = demos_[k];
            ImGui::PushID(static_cast<int>(k));
            ImGui::TableNextRow();
            index_cell(k);
            ImGui::TableNextColumn();
            if (ImGui::Selectable(scene_name(d.scene).c_str(), demo_pick_ == static_cast<int>(k),
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
                demo_pick_ = static_cast<int>(k);
            ImGui::TableNextColumn();
            int level = d.difficulty;
            ImGui::SetNextItemWidth(110 * scale_);
            if (ImGui::Combo("##difficulty", &level, kDifficulties, 4) && level != d.difficulty) {
                list[k].difficulty = level;
                change = {list, "Demo " + std::to_string(k + 1) + " plays at " + kDifficulties[level] + "."};
            }
            item_tooltip("The difficulty the game is set to while it plays (the game's demos: Very hard), "
                                  "whatever the DIP switches say; they're back as it ends.");
            ImGui::TableNextColumn();
            ImGui::Text("%.1f s", d.frames / hz);
            item_tooltip("%d frames", d.frames);
            ImGui::TableNextColumn();
            if (d.own) ImGui::Text("recorded in the editor, %u bytes", d.bytes);
            else ImGui::Text("the game's, %u bytes at %05x", d.bytes, d.data);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    const int pick = demo_pick_ >= 0 && demo_pick_ < static_cast<int>(demos_.size()) ? demo_pick_ : -1;
    const auto move = [&](int to) {
        std::swap(list[static_cast<size_t>(pick)], list[static_cast<size_t>(to)]);
        change = {list, "Moved the demo of " + scene_name(demos_[static_cast<size_t>(pick)].scene) + " to " +
                            std::to_string(to + 1) + "."};
        demo_pick_ = to;
    };
    ImGui::BeginDisabled(pick <= 0);
    if (ImGui::Button("Up")) move(pick - 1);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(pick < 0 || pick + 1 >= static_cast<int>(demos_.size()));
    if (ImGui::Button("Down")) move(pick + 1);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(pick < 0 || demos_.size() < 2);
    if (ImGui::Button("Delete")) {
        list.erase(list.begin() + pick);
        change = {list, "Took out the demo of " + scene_name(demos_[static_cast<size_t>(pick)].scene) + "."};
        demo_pick_ = -1;
    }
    ImGui::EndDisabled();
    if (demos_.size() < 2)
        item_tooltip("The attract mode needs a demo: take the Demo screen out of Screens instead.");
    else
        item_tooltip("Takes it out of the list. The data of one of the game's stays in the program ROM.");
    if (change) write_demos(change->first, change->second);

    ImGui::SeparatorText("Record a demo");
    if (!recording_) {
        ImGui::SetNextItemWidth(90 * scale_);
        if (ImGui::BeginCombo("Scene", scene_name(record_scene_).c_str())) {
            for (size_t i = 0; i < scenes.size(); ++i)
                if (ImGui::Selectable(scenes[i].name.c_str(), record_scene_ == static_cast<int>(i)))
                    record_scene_ = static_cast<int>(i);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110 * scale_);
        ImGui::Combo("Difficulty", &record_difficulty_, kDifficulties, 4);
        ImGui::SameLine();
        if (ImGui::Button("Record")) start_recording();
        item_tooltip("The game starts again from reset and goes straight to a demo of the scene, the game's "
                              "own recorder keeping the controls you play on Game. Stop and add puts it at the end of "
                              "the list; the timeline you had comes back.");
        return;
    }
    bool full = false;
    const std::vector<u8> data = in.recorded_demo(&full);
    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Recording a demo of %s (%s)", scene_name(recording_->scene).c_str(),
                       kDifficulties[recording_->difficulty]);
    if (data.empty())
        ImGui::TextDisabled("It begins as the scene fades in: play it on Game then.");
    else
        ImGui::Text("%.1f s recorded, %zu bytes", demo_frames(data) / hz, data.size());
    if (ImGui::Button("Stop and add")) stop_recording(true);
    item_tooltip("Up to the frame on Game: go back on the timeline first to leave the end out.");
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) stop_recording(false);
}

void App::screens_tab() {
    ImGui::TextWrapped("What the game runs through: the attract mode's screens till a coin goes in, a game scene by "
                       "scene, and its end. A fade's button sets that call's own; pick a step for its numbers (and Game "
                       "goes there); drag an attract screen or a scene to another place in its list.");
    std::vector<AttractStep> &steps = attract_.steps;
    Attract flow = attract_;
    std::string done;
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    // Down to what is under it: the picked step's numbers, the buttons.
    const float list_h = std::max(ImGui::GetFrameHeightWithSpacing() * 8, ImGui::GetContentRegionAvail().y - screens_below_);
    int scene_from = -1, scene_to = -1;  // a scene dragged: done once the list is drawn
    if (ImGui::BeginTable("screens", 6, flags, ImVec2(0, list_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("Step", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Fade in");
        ImGui::TableSetupColumn("Fade out");
        ImGui::TableSetupColumn("Frames");
        ImGui::TableSetupColumn("Hide");
        ImGui::TableHeadersRow();
        const auto fade_or_none = [&](u32 call, const char *none) {
            if (call) fade_cell(call);
            else ImGui::TextDisabled("%s", none);
        };
        // A row dragged onto another of its list (an attract screen, a game's
        // scene): the place it goes, before the row dropped on or after it
        // (its lower half), with a line there as it's dragged. -1: none.
        const auto drag_row = [&](const char *type, int index, const char *name) {
            if (ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload(type, &index, sizeof index);
                ImGui::Text("%s", name);
                ImGui::EndDragDropSource();
            }
        };
        const auto drop_row = [&](const char *type, int index, int *from) {
            int to = -1;
            if (ImGui::BeginDragDropTarget()) {
                const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                const bool lower = ImGui::GetIO().MousePos.y > (a.y + b.y) / 2;
                const ImGuiDragDropFlags f = ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
                if (const ImGuiPayload *p = ImGui::AcceptDragDropPayload(type, f)) {
                    const float y = lower ? b.y : a.y;
                    const ImVec2 w = ImGui::GetWindowPos();
                    ImGui::GetForegroundDrawList()->AddLine(ImVec2(w.x, y), ImVec2(w.x + ImGui::GetWindowWidth(), y),
                                                            IM_COL32(255, 210, 60, 255), 2.5f * scale_);
                    if (p->IsDelivery()) {
                        *from = *static_cast<const int *>(p->Data);
                        to = index + (lower ? 1 : 0);
                    }
                }
                ImGui::EndDragDropTarget();
            }
            return to;
        };
        // A part of the flow: a row that opens on its steps.
        const auto part = [&](const char *name, const char *summary, bool open, bool *clicked = nullptr,
                              const std::function<void()> &drag = {}) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TableNextColumn();
            const bool shown = ImGui::TreeNodeEx(name, ImGuiTreeNodeFlags_SpanAllColumns | (open ? ImGuiTreeNodeFlags_DefaultOpen : 0));
            if (clicked) *clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            if (drag) drag();
            ImGui::TableSetColumnIndex(4);
            if (summary && *summary) ImGui::TextDisabled("%s", summary);
            return shown;
        };
        if (!steps.empty() && part("Attract", "", true)) {
            for (size_t k = 0; k < steps.size(); ++k) {
                const AttractStep &st = steps[k];
                ImGui::PushID(static_cast<int>(k));
                ImGui::TableNextRow();
                index_cell(k);
                ImGui::TableNextColumn();
                if (ImGui::Selectable(st.name.c_str(), screen_pick_ == static_cast<int>(k))) {
                    screen_pick_ = static_cast<int>(k);
                    flow_pick_ = {};
                    if (!game_lock_ && !list_go(attract_frame(k)))
                        message(st.name + ": the timeline doesn't get there (a game begins on it before the attract mode shows "
                                          "it). To see it: Timeline > Record from here at an early frame, and let it run.");
                }
                const bool notice = st.name == "Notice";
                if (notice && attract_.select <= 0 && attract_.fbi <= 0)
                    item_tooltip("Shows nothing as the game has it: both its parts are hidden.");
                // Dragged to another place in the loop.
                drag_row("TAD_FLOW_SCREEN", static_cast<int>(k), st.name.c_str());
                int from = -1;
                if (int to = drop_row("TAD_FLOW_SCREEN", static_cast<int>(k), &from);
                    to >= 0 && from >= 0 && from < static_cast<int>(flow.steps.size()) && to != from && to != from + 1) {
                    const AttractStep moved = flow.steps[static_cast<size_t>(from)];
                    flow.steps.erase(flow.steps.begin() + from);
                    if (to > from) --to;
                    flow.steps.insert(flow.steps.begin() + to, moved);
                    done = "Moved " + moved.name + ".";
                    screen_pick_ = to;
                    flow_pick_ = {};
                }
                ImGui::TableNextColumn();
                fade_or_none(st.fade_in, notice ? "its parts'" : "-");
                ImGui::TableNextColumn();
                fade_or_none(st.fade_out, "-");
                if (notice) {
                    // Its hidden parts: rows of their own, Hide on as the game has them.
                    const auto hidden = [&](const char *name, int on, u32 fade, const char *about, bool select) {
                        if (on < 0) return;
                        ImGui::PushID(name);
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TableNextColumn();
                        ImGui::Indent(14 * scale_);
                        if (on) ImGui::TextUnformatted(name);
                        else ImGui::TextDisabled("%s", name);
                        item_tooltip("%s", about);
                        ImGui::Unindent(14 * scale_);
                        ImGui::TableNextColumn();
                        fade_or_none(fade, "-");
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("the Notice's");
                        ImGui::TableNextColumn();
                        ImGui::TableNextColumn();
                        bool hide = on == 0;
                        if (ImGui::Checkbox("##hide", &hide)) {
                            (select ? flow.select : flow.fbi) = hide ? 0 : 1;
                            done = std::string(name) + (hide ? " is hidden again." : " shows.");
                        }
                        item_tooltip("Left in the game, but cut off: hidden as the game has it.");
                        ImGui::PopID();
                    };
                    hidden("Scene select", attract_.select, attract_.select_fade,
                           "The coin counts (power on time, income, starts, joins, continues) and \"Scene ?\", when the "
                           "controls set below are held as the Notice screen begins. Tap the next button for the next scene, "
                           "the back button for the one before (counted from 1), still holding a direction; let go of all "
                           "to leave: the next game begins there.",
                           true);
                    hidden("FBI notice", attract_.fbi, attract_.fbi_fade,
                           "\"Winners don't use drugs\", after the scene select (if it came).", false);
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        if (flow_) {
            const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
            const auto fixed = [&](const std::vector<FlowStep> &list, bool *played) {
                int sum = 0;
                for (const FlowStep &st : list) {
                    const int f = flow_frames(st);
                    if (f < 0) *played = true;
                    else sum += f;
                }
                return sum;
            };
            const auto summary = [&](const std::vector<FlowStep> &list) {
                bool played = false;
                const int sum = fixed(list, &played);
                char buf[48];
                std::snprintf(buf, sizeof buf, "%d f%s", sum, played ? " + play" : "");
                return std::string(buf);
            };
            ImGui::PushID("game");
            if (part("Game", "", true)) {
                for (size_t k = 0; k < flow_.start.size(); ++k) flow_row(flow_.start[k], {0, -1, static_cast<int>(k)}, k);
                for (size_t i = 0; i < flow_.scenes.size() && i < scenes.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    bool clicked = false;
                    const bool open = part(scenes[i].name.c_str(), summary(flow_.scenes[i]).c_str(), flow_pick_.scene == static_cast<int>(i), &clicked,
                                           [&] {
                                               // Dragged: the game plays it there.
                                               drag_row("TAD_FLOW_SCENE", static_cast<int>(i), scenes[i].name.c_str());
                                               int from = -1;
                                               if (const int to = drop_row("TAD_FLOW_SCENE", static_cast<int>(i), &from); to >= 0) {
                                                   scene_from = from;
                                                   scene_to = to;
                                               }
                                           });
                    // Game: where its play begins, if the timeline played
                    // it; if not, as the Scenes list's pick (a new game
                    // there, asked first if it throws presses away).
                    if (clicked && !game_lock_) {
                        bool went = false;
                        for (size_t k = 0; k < flow_.scenes[i].size() && !went; ++k)
                            if (flow_frames(flow_.scenes[i][k]) < 0) {
                                went = list_go(flow_frame({1, static_cast<int>(i), static_cast<int>(k)}));
                                break;
                            }
                        if (!went) go_to_scene(static_cast<int>(i));
                    }
                    if (open) {
                        for (size_t k = 0; k < flow_.scenes[i].size(); ++k)
                            flow_row(flow_.scenes[i][k], {1, static_cast<int>(i), static_cast<int>(k)}, k);
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
                for (size_t k = 0; k < flow_.over.size(); ++k) flow_row(flow_.over[k], {2, -1, static_cast<int>(k)}, k);
                ImGui::TreePop();
            }
            ImGui::PopID();
            if (!flow_.ending.empty() && part("End game", summary(flow_.ending).c_str(), true)) {
                for (size_t k = 0; k < flow_.ending.size(); ++k) flow_row(flow_.ending[k], {3, -1, static_cast<int>(k)}, k);
                ImGui::TreePop();
            }
        }
        ImGui::EndTable();
    }
    const Below below{screens_below_};
    // A scene dragged to another place: the game plays the scenes in that
    // order (as the Scenes window's arrows have it), the pick with it.
    if (const int n = static_cast<int>(doc_.inspect().scenes().size());
        scene_from >= 0 && scene_from < n && scene_to >= 0 && scene_to <= n && scene_to != scene_from && scene_to != scene_from + 1) {
        std::vector<int> order(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) order[static_cast<size_t>(i)] = i;
        int to = scene_to;
        order.erase(order.begin() + scene_from);
        if (to > scene_from) --to;
        order.insert(order.begin() + to, scene_from);
        if (flow_pick_.scene >= 0)
            flow_pick_.scene = static_cast<int>(std::find(order.begin(), order.end(), flow_pick_.scene) - order.begin());
        arrange_scenes(order, to);
    }
    // The flow step picked: its numbers.
    const FlowStep *picked = nullptr;
    if (flow_pick_.part == 0 && flow_pick_.step < static_cast<int>(flow_.start.size())) picked = &flow_.start[static_cast<size_t>(flow_pick_.step)];
    if (flow_pick_.part == 1 && flow_pick_.scene < static_cast<int>(flow_.scenes.size()) &&
        flow_pick_.step < static_cast<int>(flow_.scenes[static_cast<size_t>(flow_pick_.scene)].size()))
        picked = &flow_.scenes[static_cast<size_t>(flow_pick_.scene)][static_cast<size_t>(flow_pick_.step)];
    if (flow_pick_.part == 2 && flow_pick_.step < static_cast<int>(flow_.over.size())) picked = &flow_.over[static_cast<size_t>(flow_pick_.step)];
    if (flow_pick_.part == 3 && flow_pick_.step < static_cast<int>(flow_.ending.size())) picked = &flow_.ending[static_cast<size_t>(flow_pick_.step)];
    if (picked && flow_pick_.step >= 0) {
        flow_details(*picked, flow_pick_);
        if (!done.empty()) write_attract(flow, done);
        return;
    }
    const int pick = screen_pick_ >= 0 && screen_pick_ < static_cast<int>(steps.size()) ? screen_pick_ : -1;
    if (pick >= 0) {
        const std::string name = steps[static_cast<size_t>(pick)].name;
        ImGui::BeginDisabled(pick == 0);
        if (ImGui::Button("Up")) {
            std::swap(flow.steps[static_cast<size_t>(pick)], flow.steps[static_cast<size_t>(pick) - 1]);
            done = "Moved " + name + " up.";
            screen_pick_ = pick - 1;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(pick + 1 >= static_cast<int>(steps.size()));
        if (ImGui::Button("Down")) {
            std::swap(flow.steps[static_cast<size_t>(pick)], flow.steps[static_cast<size_t>(pick) + 1]);
            done = "Moved " + name + " down.";
            screen_pick_ = pick + 1;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Duplicate")) {
            flow.steps.insert(flow.steps.begin() + pick + 1, flow.steps[static_cast<size_t>(pick)]);
            done = name + " comes twice.";
            screen_pick_ = pick + 1;
        }
        item_tooltip("It comes again right after (two Demo screens: two demos in a row).");
        ImGui::SameLine();
        ImGui::BeginDisabled(steps.size() < 2);
        if (ImGui::Button("Delete")) {
            flow.steps.erase(flow.steps.begin() + pick);
            done = "Took " + name + " out of the attract mode.";
            screen_pick_ = -1;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(130 * scale_);
    if (ImGui::BeginCombo("##add", "Add a screen")) {
        for (const AttractStep &s : attract_.screens)
            if (ImGui::Selectable(s.name.c_str())) {
                flow.steps.insert(pick >= 0 ? flow.steps.begin() + pick + 1 : flow.steps.end(), s);
                done = "Added " + s.name + ".";
                screen_pick_ = pick >= 0 ? pick + 1 : static_cast<int>(flow.steps.size()) - 1;
            }
        ImGui::EndCombo();
    }
    item_tooltip("After the one picked (or at the end).");
    ImGui::SameLine();
    {
        bool as_game = flow.steps.size() == attract_.screens.size();
        for (size_t i = 0; as_game && i < flow.steps.size(); ++i)
            as_game = flow.steps[i].routine == attract_.screens[i].routine && flow.steps[i].screen == attract_.screens[i].screen;
        ImGui::BeginDisabled(as_game);
        if (ImGui::Button("As the game has them")) {
            flow.steps = attract_.screens;
            done = "The attract mode's screens are the game's again.";
        }
        ImGui::EndDisabled();
    }

    // The scene select's controls.
    if (attract_.select_hold >= 0 && ImGui::CollapsingHeader("Scene select's controls")) {
        static constexpr const char *kBits[] = {"Up", "Down", "Left", "Right", "Button 1", "Button 2", "Button 3", "Bit 7"};
        for (int player = 0; player < 2; ++player) {
            ImGui::PushID(player);
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Player %d holds", player + 1);
            for (int b = 0; b < 7; ++b) {
                ImGui::SameLine();
                const int bit = 1 << (b + 8 * player);
                bool on = (attract_.select_hold & bit) != 0;
                if (ImGui::Checkbox(kBits[b], &on)) {
                    const int hold = on ? attract_.select_hold | bit : attract_.select_hold & ~bit;
                    if (!hold) {
                        message("The scene select needs something held.");
                    } else {
                        flow.select_hold = hold;
                        done = "The scene select's controls changed.";
                    }
                }
            }
            ImGui::PopID();
        }
        item_tooltip("Held as the Notice screen begins, and nothing else (the game sees all the controls at once).");
        if (attract_.select_next >= 0) {
            ImGui::SetNextItemWidth(110 * scale_);
            int next = attract_.select_next;
            if (ImGui::Combo("Next scene", &next, kBits, 8) && next != attract_.select_next) {
                if (next == attract_.select_back) {
                    message("The back button is that one: pick another.");
                } else {
                    flow.select_next = next;
                    done = std::string("Player 1's ") + kBits[next] + " goes to the next scene.";
                }
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110 * scale_);
            int back = attract_.select_back;
            if (ImGui::Combo("Scene before", &back, kBits, 8) && back != attract_.select_back) {
                if (back == attract_.select_next) {
                    message("The next button is that one: pick another.");
                } else {
                    flow.select_back = back;
                    done = std::string("Player 1's ") + kBits[back] + " goes to the scene before.";
                }
            }
            item_tooltip("Player 1's, as it's pressed.");
        }
        if (attract_.select <= 0) ImGui::TextDisabled("The scene select is hidden: untick its Hide above to use these.");
    }
    if (!done.empty()) write_attract(flow, done);
}

const Fades &App::fades() {
    if (fades_revision_ != doc_.revision()) {
        fades_revision_ = doc_.revision();
        fades_ = doc_.inspect().fades();
    }
    return fades_;
}

constexpr const char *kFadeEvery[] = {"every frame", "every 2 frames", "every 4 frames", "every 8 frames", "every 16 frames"};

static int fade_every_index(int every) {
    int i = 0;
    while (i < 4 && (1 << i) < every) ++i;
    return i;
}

// The most frames it takes: 15 steps a part at most (4 bits a channel).
static int fade_frames(const Fade &f) { return f.cut ? 1 : (f.grey ? 15 * f.grey_every : 0) + 15 * f.every; }

static std::string fade_summary(const Fade &f) {
    if (f.cut) return "cut";
    char buf[48];
    std::snprintf(buf, sizeof buf, "%s%d f", f.grey ? "grey, " : "", fade_frames(f));
    return buf;
}

int App::flow_frames(const FlowStep &st) {
    if (st.frames < 0) return -1;
    int f = st.frames;
    for (const u32 call : {st.fade_in, st.fade_out})
        if (const Fade *fd = call ? fades().of(call) : nullptr) f += fade_frames(*fd);
    return f;
}

// A screen of the attract mode: where its section of the timeline begins
// (the high scores, the TAD logo, the title, a demo's scene), its fade in
// done and half a second on. One that shows nothing of its own (the
// notice, its parts hidden as the game has them): where the next begins.
int App::attract_frame(size_t step) {
    const std::vector<AttractStep> &steps = attract_.steps;
    const std::vector<Section> sections = timeline_.sections();
    for (size_t k = step; k < steps.size(); ++k) {
        std::string want = steps[k].name;
        for (char &c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const bool demo = want == "demo";
        for (const Section &x : sections) {
            std::string name = x.name;
            for (char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (demo ? !(name.starts_with("demo") && x.scene >= 0) : name != want) continue;
            if (k != step) return x.start;
            int f = x.start;
            if (const Fade *fd = steps[k].fade_in ? fades().of(steps[k].fade_in) : nullptr) f += fade_frames(*fd);
            return std::min(f + 30, x.end - 1);
        }
    }
    return -1;
}

// Step k of `steps`, a part of the timeline's section x. A step with a
// fade: the fades as the timeline ran them (its frames fading), the steps
// before the first played one (-1 frames: as it's played) taking them from
// where x begins, the steps after the last one from its end; what shows: its
// fade in done and half a second on (a step that is its fade alone: the
// middle of it), or the middle of its fade out. Else by the frames each
// takes: the steps before the first played one from where x begins, the
// first played one from `shown` (where the play begins), the steps after it
// from `clear` (where it ended), the last ones back from the end of x.
int App::walk_steps(const std::vector<FlowStep> &steps, size_t k, const Section &x, int shown, int clear) {
    if (k >= steps.size()) return -1;
    const auto fade = [&](u32 call) {
        const Fade *fd = call ? fades().of(call) : nullptr;
        return fd ? fade_frames(*fd) : 0;
    };
    std::vector<std::pair<int, int>> runs;  // [from, to) fading
    for (int f = x.start; f < x.end; ++f) {
        const FrameState *fs = timeline_.state_at(f);
        if (!fs || !fs->fading) continue;
        if (!runs.empty() && runs.back().second == f) runs.back().second = f + 1;
        else runs.push_back({f, f + 1});
    }
    const int n = static_cast<int>(steps.size());
    int first_played = n, last_played = -1;
    for (int j = 0; j < n; ++j)
        if (flow_frames(steps[static_cast<size_t>(j)]) < 0) {
            first_played = std::min(first_played, j);
            last_played = j;
        }
    const int kk = static_cast<int>(k);
    int run_in = -1, run_out = -1;
    if (kk < first_played) {
        int r = 0;
        for (int j = 0; j <= kk; ++j) {
            const FlowStep &s = steps[static_cast<size_t>(j)];
            if (s.fade_in) {
                if (j == kk) run_in = r;
                ++r;
            }
            if (s.fade_out) {
                if (j == kk) run_out = r;
                ++r;
            }
        }
    } else if (kk > last_played && last_played >= 0) {
        // Not the fades from before the play ended.
        const int from = std::max(shown, clear);
        std::erase_if(runs, [&](const std::pair<int, int> &r) { return r.first < from; });
        int r = static_cast<int>(runs.size()) - 1;
        for (int j = n - 1; j >= kk; --j) {
            const FlowStep &s = steps[static_cast<size_t>(j)];
            if (s.fade_out) {
                if (j == kk) run_out = r;
                --r;
            }
            if (s.fade_in) {
                if (j == kk) run_in = r;
                --r;
            }
        }
    }
    const auto run = [&](int i) { return i >= 0 && i < static_cast<int>(runs.size()) ? &runs[static_cast<size_t>(i)] : nullptr; };
    const FlowStep &picked = steps[k];
    if (const auto *in = run(run_in))
        return std::clamp(picked.frames > 0 ? in->second + std::min(picked.frames / 2, 30) : (in->first + in->second) / 2,
                          x.start, x.end - 1);
    if (const auto *out = run(run_out)) return (out->first + out->second) / 2;
    // The fixed frames of the steps from i on, till the next played one.
    const auto fixed_from = [&](size_t i) {
        int sum = 0;
        for (; i < steps.size() && flow_frames(steps[i]) >= 0; ++i) sum += flow_frames(steps[i]);
        return sum;
    };
    bool any_played = false;
    for (const FlowStep &st : steps) any_played |= flow_frames(st) < 0;
    int at = x.start, played = 0;
    for (size_t j = 0; j <= k && j < steps.size(); ++j) {
        const FlowStep &st = steps[j];
        const int f = flow_frames(st);
        int start = at, end;
        if (f < 0) {
            if (played == 0 && shown >= 0) start = shown;
            // Where it ends: the scene cleared; else the fixed steps after
            // it back from the end.
            end = played == 0 && clear >= 0 ? clear : x.end - fixed_from(j + 1);
            ++played;
            if (j == k) return std::clamp(played == 1 && shown >= 0 ? start : start + 30, x.start, x.end - 1);
        } else {
            // After the last played step: back from the end.
            if (any_played && played > 0) {
                bool more = false;
                for (size_t i = j; i < steps.size(); ++i) more |= flow_frames(steps[i]) < 0;
                if (!more) start = std::max(at, x.end - fixed_from(j));
            }
            end = start + f;
            if (j == k) {
                const int in = fade(st.fade_in), out = fade(st.fade_out), own = std::max(f - in - out, 0);
                return std::clamp(start + in + (own > 0 ? std::min(own / 2, 30) : out / 2), x.start, x.end - 1);
            }
        }
        at = end;
    }
    return -1;
}

// A step of a game: its section on the timeline (the start's: where the game
// begins; a scene's: the scene, not in a demo; the players out: the game
// after a scene; the ending), then its steps (walk_steps()). -1: no such
// section; -2: the section, but the timeline doesn't reach the step (the
// scene not cleared).
int App::flow_frame(FlowPick key) {
    const std::vector<Section> sections = timeline_.sections();
    const Section *x = nullptr;
    int shown = -1, clear = -1;
    const std::vector<FlowStep> *steps = nullptr;
    bool scene_seen = false;
    for (const Section &s : sections) {
        const bool demo = s.name.starts_with("demo");
        if (key.part == 0 && s.name == "game") x = &s;
        if (key.part == 1 && s.scene == key.scene && !demo) x = &s;
        if (key.part == 2 && s.name == "game" && scene_seen) x = &s;
        if (key.part == 3 && s.name == "ending") x = &s;
        if (s.scene >= 0 && !demo) scene_seen = true;
        if (x) break;
    }
    switch (key.part) {
    case 0: steps = &flow_.start; break;
    case 1:
        if (key.scene >= 0 && key.scene < static_cast<int>(flow_.scenes.size())) steps = &flow_.scenes[static_cast<size_t>(key.scene)];
        break;
    case 2: steps = &flow_.over; break;
    case 3: steps = &flow_.ending; break;
    default: break;
    }
    if (!x || !steps || key.step < 0) return -1;
    if (key.part == 1) {
        shown = scene_shown_at(*x);
        for (int f = x->start; f < x->end; ++f)
            if (const FrameState *st = timeline_.state_at(f); st && st->enemies_left == 0 && st->enemies != 0xff) {
                clear = f;
                break;
            }
        // Its play, or what comes once it's cleared, not reached on the timeline.
        int first_played = static_cast<int>(steps->size());
        for (size_t j = 0; j < steps->size(); ++j)
            if (flow_frames((*steps)[j]) < 0) {
                first_played = static_cast<int>(j);
                break;
            }
        if ((key.step >= first_played && shown < 0) || (key.step > first_played && clear < 0)) return -2;
    } else if (key.part == 2) {
        shown = x->start;
    }
    return walk_steps(*steps, static_cast<size_t>(key.step), *x, shown, clear);
}

void App::flow_row(const FlowStep &st, FlowPick key, size_t index) {
    ImGui::PushID(key.part * 1000 + key.step);
    ImGui::TableNextRow();
    index_cell(index);
    ImGui::TableNextColumn();
    if (ImGui::Selectable(st.name.c_str(), flow_pick_ == key)) {
        flow_pick_ = key;
        screen_pick_ = -1;
        // Game: where it shows on the timeline (a scene not played there: as
        // the Scenes list's pick, a new game at it).
        if (!game_lock_) {
            const int f = flow_frame(key);
            if (f >= 0) list_go(f);
            else if (key.part == 1 && f == -1) go_to_scene(key.scene);
            else
                message(st.name + ": the timeline doesn't get there" +
                        (f == -2 ? " (the scene isn't cleared on it): play the scene through, then pick it again."
                                 : ": play on until the game shows it, then pick it again."));
        }
    }
    if (!st.about.empty()) item_tooltip("%s", st.about.c_str());
    for (const u32 call : {st.fade_in, st.fade_out}) {
        ImGui::TableNextColumn();
        if (call) fade_cell(call);
        else ImGui::TextDisabled("-");
    }
    ImGui::TableNextColumn();
    const int f = flow_frames(st);
    if (f < 0) {
        ImGui::TextDisabled("as played");
    } else if (f > 0) {
        ImGui::Text("%d", f);
        if (ImGui::BeginItemTooltip()) {
            const double hz = doc_.game().video().refresh_hz;
            ImGui::Text("%.1f s", f / hz);
            if (st.fade_in || st.fade_out)
                ImGui::TextDisabled("with its fades as their routines count them: a busy game can take longer");
            ImGui::EndTooltip();
        }
    }
    ImGui::TableNextColumn();
    ImGui::PopID();
}

void App::flow_details(const FlowStep &st, FlowPick key) {
    const std::vector<SceneInfo> &scenes = doc_.inspect().scenes();
    std::string head = st.name;
    if (key.part == 1 && key.scene >= 0 && key.scene < static_cast<int>(scenes.size()))
        head = scenes[static_cast<size_t>(key.scene)].name + ": " + head;
    ImGui::SeparatorText(head.c_str());
    if (!st.about.empty()) ImGui::TextWrapped("%s", st.about.c_str());
    // The ending's: see each on Game.
    if (key.part == 3 && !flow_.endings.empty() && !scenes.empty()) {
        ImGui::TextDisabled("See it on Game:");
        for (size_t k = 0; k < flow_.endings.size(); ++k) {
            const GameFlow::Ending &e = flow_.endings[k];
            ImGui::SameLine();
            ImGui::PushID(static_cast<int>(k));
            if (ImGui::SmallButton(e.name.c_str())) {
                if (timeline_has_only_a_new_game()) play_ending(static_cast<int>(k));
                else ending_ask_ = static_cast<int>(k);
            }
            item_tooltip("%s\nA new game at %s, cleared as its play begins, plays on into the ending: the "
                                  "first three pictures are this one's.",
                                  e.about.c_str(), scenes.back().name.c_str());
            ImGui::PopID();
        }
        if (ending_ask_ >= 0 && !ImGui::IsPopupOpen("Play the ending?")) ImGui::OpenPopup("Play the ending?");
        if (ImGui::BeginPopupModal("Play the ending?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("A new game at %s, on into the ending, throws away what was played on the timeline,\n"
                        "and it can't come back (save the timeline first to keep it).",
                        scenes.back().name.c_str());
            if (ImGui::Button("New game there")) {
                play_ending(ending_ask_);
                ending_ask_ = -1;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                ending_ask_ = -1;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    // Where the timeline runs again from once it changes.
    const int from = key.part == 1 ? first_frame_of(key.scene, key.scene) : 0;
    for (size_t k = 0; k < st.values.size(); ++k) {
        const FlowValue &v = st.values[k];
        if (v.at.empty()) continue;
        ImGui::PushID(static_cast<int>(k));
        int value = 0;
        if (rom_input("##v", v.at.front(), 0, &value, v.hex, 90 * scale_)) {
            value = std::clamp(value, v.min, v.max);
            if (v.hex && v.name.find("clock") != std::string::npos && ((value & 15) > 9 || (value >> 4) > 9))
                message("The clock counts in BCD: each digit 0-9.");
            else
                for (const RomValue &r : v.at) set_rom(r, value, key.scene, from);
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(v.name.c_str());
        if (!v.about.empty()) item_tooltip("%s", v.about.c_str());
        if (v.sound) {
            const std::vector<SoundInfo> &list = sound_list();
            const auto snd = std::find_if(list.begin(), list.end(), [&](const SoundInfo &x) { return x.code == v.at.front().value; });
            if (snd != list.end()) {
                ImGui::SameLine();
                ImGui::TextDisabled("(%s)", snd->kind == SoundInfo::Kind::Music ? "music"
                                            : snd->kind == SoundInfo::Kind::Fm ? "effect, FM"
                                                                                : "effect, samples");
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(audio_ == nullptr);
            if (ImGui::SmallButton(playing_code_ == v.at.front().value ? "Again" : "Play")) play_sound(v.at.front().value);
            ImGui::EndDisabled();
        }
        if (v.at.size() > 1) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%zu places)", v.at.size());
        }
        ImGui::PopID();
    }
    if (st.values.empty()) ImGui::TextDisabled("Nothing to change here but its fades.");
}

// How each player looks: whose character's animations it plays, in which
// colour (Inspect::player_looks()).
void App::players_window() {
    ImGui::SetNextWindowSize(ImVec2(420 * scale_, 360 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Players", &show_players_)) {
        ImGui::End();
        return;
    }
    Inspect &in = doc_.inspect();
    const std::span<const u8> dump = doc_.dumped_region("maincpu");
    if (players_revision_ != doc_.revision()) {
        players_revision_ = doc_.revision();
        players_ = in.player_looks(dump);
        players_want_ = players_.players;
        players_palette_ = in.scene_palette(0);
    }
    // The pictures in the colours the first scene's setup loads, not the
    // palette as it is now: that fades with the game, and the attract mode's
    // screens have colours of their own.
    struct Pens {
        const std::vector<u32> *&at;
        ~Pens() { at = nullptr; }
    } pens{pen_palette_};
    if (!players_palette_.empty()) pen_palette_ = &players_palette_;
    if (!players_.found || players_.players.size() < 2) {
        ImGui::TextWrapped("The players' looks are known for Blood Bros. for now.");
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("Each player plays a character's animations (standing, walking, firing, dodging, falling, "
                       "cheering, walking off) in a colour. The game has each its own character, player 1 in colour 1 "
                       "and player 2 in colour 2. The edit fits the PCB's EPROMs: the players' code points at the "
                       "other's animations, and the colour is an operand.");
    if (players_.players.size() > 2)
        ImGui::TextWrapped("With %d players, players 3 on are native mode's: each pair runs a copy of the players' code "
                           "with its own characters, and each of them takes its character's colours in one of six tints "
                           "(its crosshair and its number on the HUD too).",
                           static_cast<int>(players_.players.size()));
    std::vector<PlayerLook> &want = players_want_;
    if (want.size() != players_.players.size()) want = players_.players;
    std::string done;
    // The game's two characters: player 1's and player 2's.
    static const char *const names[] = {"Cowboy", "Indian"};
    static const char *const called[] = {"the cowboy", "the Indian"};
    // Each tint as it shows (kTints: blue, red, green, yellow, magenta, cyan).
    static const ImVec4 tint_rgb[] = {{0.35f, 0.5f, 1.0f, 1}, {1.0f, 0.3f, 0.3f, 1}, {0.3f, 0.9f, 0.3f, 1},
                                      {1.0f, 0.9f, 0.2f, 1},  {1.0f, 0.35f, 1.0f, 1}, {0.3f, 0.95f, 1.0f, 1}};
    if (ImGui::BeginTable("players", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Player");
        ImGui::TableSetupColumn("Looks");
        ImGui::TableSetupColumn("Character and colour", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (int n = 0; n < static_cast<int>(std::min<size_t>(want.size(), std::size(player_tex_))); ++n) {
            PlayerLook &l = want[static_cast<size_t>(n)];
            const bool tinted = n >= 2;
            ImGui::PushID(n);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("Player %d", n + 1);
            if (tinted) ImGui::TextDisabled(n % 2 ? "player 2's side" : "player 1's side");
            ImGui::TableNextColumn();
            const int who = l.character < 0 ? n % 2 : l.character;
            // Players 3 on: the character's colour in its tint, as the game
            // makes it (PlayerLooks::tint_channels).
            const u32 colour = tinted ? static_cast<u32>(players_.game[static_cast<size_t>(who)].colour) : static_cast<u32>(l.colour);
            const bool tint_known = tinted && l.colour >= 0 && l.colour < static_cast<int>(players_.tint_channels.size());
            const bool custom = tinted && players_.custom && l.colour == static_cast<int>(players_.tints.size());
            // Pens `first` to `last` of colour `of` in the player's tint (or
            // colour of its own), as a pen of `side`'s character (0 the
            // cowboy, 1 the Indian) takes it.
            const auto tint = [&](int side, u32 of, std::pair<int, int> pens) -> Recolour {
                if ((!tint_known && !custom) || side < 0 || side > 1) return {};
                if (custom) {
                    const auto [high, low] = players_.custom_channels[static_cast<size_t>(side)];
                    const u32 own = l.rgb;
                    return [of, pens, high, low, own](u32 c, int pen, u32 argb) {
                        if (c != of || pen < pens.first || pen > pens.second) return argb;
                        // As the game has them: 4 bits a channel.
                        const u32 v[3] = {(argb >> 16 & 0xff) / 17, (argb >> 8 & 0xff) / 17, (argb & 0xff) / 17};
                        u32 out = argb & 0xff000000u;
                        for (int o = 0; o < 3; ++o)
                            out |= 17 * custom_channel(v[high], v[low], own >> (8 - 4 * o) & 15) << (16 - 8 * o);
                        return out;
                    };
                }
                const std::array<int, 3> m = players_.tint_channels[static_cast<size_t>(l.colour)][static_cast<size_t>(side)];
                return [of, m, pens](u32 c, int pen, u32 argb) {
                    if (c != of || pen < pens.first || pen > pens.second) return argb;
                    const u32 rgb[3] = {argb >> 16 & 0xff, argb >> 8 & 0xff, argb & 0xff};
                    return (argb & 0xff000000u) | rgb[m[0]] << 16 | rgb[m[1]] << 8 | rgb[m[2]];
                };
            };
            const Recolour clothes = tint(who, colour, players_.tinted_pens[static_cast<size_t>(who & 1)]);
            sprites_preview(in.frame_sprites(players_.frames[static_cast<size_t>(who)], colour), 2.0f, &player_tex_[static_cast<size_t>(n)],
                            nullptr, &clothes);
            // Its crosshair: its side's (whatever its character), in colour 0.
            if (players_.crosshairs.size() == 2 && !players_.crosshairs[static_cast<size_t>(n % 2)].empty()) {
                const int side = n % 2;
                const std::vector<u32> &frames = players_.crosshairs[static_cast<size_t>(side)];
                const u32 frame = frames[static_cast<size_t>(ImGui::GetTime() * 60 / 8) % frames.size()];  // 8 frames each
                const Recolour cross = tint(side, 0, players_.crosshair_pens[static_cast<size_t>(side)]);
                ImGui::SameLine();
                sprites_preview(in.frame_sprites(frame, 0), 2.0f, &cross_tex_[static_cast<size_t>(n)], nullptr, &cross);
            }
            if (tinted && (custom || (l.colour >= 0 && l.colour < static_cast<int>(std::size(tint_rgb))))) {
                ImGui::SameLine();
                const ImVec4 swatch = custom ? ImVec4((l.rgb >> 8 & 15) / 15.0f, (l.rgb >> 4 & 15) / 15.0f, (l.rgb & 15) / 15.0f, 1)
                                             : tint_rgb[l.colour];
                ImGui::ColorButton("##tint", swatch, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker,
                                   ImVec2(14 * scale_, 14 * scale_));
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(140 * scale_);
            if (ImGui::BeginCombo("Character", l.character < 0 ? "edited otherwise" : names[l.character])) {
                for (int c = 0; c < 2; ++c)
                    if (ImGui::Selectable(names[c], c == l.character) && c != l.character) {
                        l.character = c;
                        done = "Player " + std::to_string(n + 1) + " plays " + called[c] + ".";
                    }
                ImGui::EndCombo();
            }
            item_tooltip("Whose animations this player plays: the game has two characters, the cowboy (player "
                                  "1's) and the Indian (player 2's). Any player can play either, more than one the same. "
                                  "Its crosshair stays its side's.");
            ImGui::SetNextItemWidth(140 * scale_);
            if (tinted) {
                const std::vector<std::string> &tints = players_.tints;
                const int own = static_cast<int>(tints.size());  // past the tints: a colour of its own
                const bool known = l.colour >= 0 && l.colour < own;
                if (ImGui::BeginCombo("Colour", known ? tints[static_cast<size_t>(l.colour)].c_str() : custom ? "Custom" : "?")) {
                    for (int t = 0; t < own; ++t)
                        if (ImGui::Selectable(tints[static_cast<size_t>(t)].c_str(), t == l.colour) && t != l.colour) {
                            l.colour = t;
                            done = "Player " + std::to_string(n + 1) + " in " + tints[static_cast<size_t>(t)] + ".";
                        }
                    if (players_.custom && ImGui::Selectable("Custom", custom) && !custom) {
                        // From the tint it had: its channels full, the rest none.
                        static constexpr u32 kFull[] = {0x00f, 0xf00, 0x0f0, 0xff0, 0xf0f, 0x0ff};
                        if (known && l.colour < static_cast<int>(std::size(kFull))) l.rgb = kFull[l.colour];
                        l.colour = own;
                        done = "Player " + std::to_string(n + 1) + " in a colour of its own.";
                    }
                    ImGui::EndCombo();
                }
                item_tooltip("Its character's colours in this tint: each of their red, green and blue the "
                                      "brightest of them or the dimmest. Custom: a colour of its own. Four or six "
                                      "players begin with it %s.",
                                      players_.tints[static_cast<size_t>(players_.game[static_cast<size_t>(n)].colour)].c_str());
                if (custom) {
                    // The picture follows the sliders; the ROM takes it once they're let go.
                    int c[3] = {static_cast<int>(l.rgb >> 8 & 15), static_cast<int>(l.rgb >> 4 & 15), static_cast<int>(l.rgb & 15)};
                    ImGui::SetNextItemWidth(140 * scale_);
                    if (ImGui::SliderInt3("Red Green Blue", c, 0, 15))
                        l.rgb = static_cast<u32>(c[0]) << 8 | static_cast<u32>(c[1]) << 4 | static_cast<u32>(c[2]);
                    if (ImGui::IsItemDeactivatedAfterEdit()) done = "Player " + std::to_string(n + 1) + "'s colour changed.";
                    item_tooltip("Its colour, 0 to 15 a channel, as the hardware has them. Each of its "
                                          "character's tinted pens (and its crosshair's) gets the pen's dimmest channel "
                                          "plus this much of how far its brightest is over it: 15 the brightest, 0 the "
                                          "dimmest. Its number on the HUD takes the nearest of the six tints, or grey "
                                          "(the text layer has no palette to spare).");
                }
            } else {
                // The picture follows the slider; the ROM takes it once it's let go.
                ImGui::SliderInt("Colour", &l.colour, 0, 15);
                if (ImGui::IsItemDeactivatedAfterEdit()) done = "Player " + std::to_string(n + 1) + "'s colour changed.";
                item_tooltip("The sprite colour (palette) its sprites take: the game's is %d.",
                                      players_.game[static_cast<size_t>(n)].colour);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    bool own = true;
    for (size_t n = 0; n < players_.players.size() && n < players_.game.size(); ++n)
        own &= players_.players[n] == players_.game[n];
    ImGui::BeginDisabled(own);
    if (ImGui::Button("As the game has it")) {
        want = players_.game;
        done = players_.players.size() > 2 ? "The players look as the game and four or six players have them."
                                            : "The players look as the game has them.";
    }
    ImGui::EndDisabled();
    if (!done.empty()) {
        for (PlayerLook &l : want)
            if (l.character < 0) l.character = static_cast<int>(&l - want.data()) % 2;
        ScriptWrites out;
        std::string error;
        if (!in.set_player_looks(dump, want, free_from(), out, error)) {
            message(error);
            want = players_.players;
        } else {
            doc_.begin_edit();
            for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
            doc_.end_edit();
            if (doc_.take_bytes_changed()) rom_changed(0);
            message(done);
        }
    }
    ImGui::End();
}

void App::high_scores_window() {
    ImGui::SetNextWindowSize(ImVec2(420 * scale_, 560 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("High scores", &show_high_scores_)) {
        ImGui::End();
        return;
    }
    Inspect &in = doc_.inspect();
    if (high_scores_revision_ != doc_.revision()) {
        high_scores_revision_ = doc_.revision();
        high_scores_ = in.high_scores();
    }
    if (high_scores_.entries.empty()) {
        ImGui::TextWrapped("The high score table is known for Blood Bros. for now.");
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("The table the game begins with at power on (a game's scores come into it in their place till "
                       "it's off again). Its best is also the HI score shown at the top before the first game.");
    std::vector<HighScore> want = high_scores_.entries;
    std::string done;
    const std::vector<SceneInfo> &scenes = in.scenes();
    const auto area_name = [&](int area) -> std::string {
        if (area == high_scores_.all) return "ALL";
        char buf[8];
        std::snprintf(buf, sizeof buf, "%X-%X", area >> 4, area & 15);
        return buf;
    };
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    const float list_h = std::max(ImGui::GetFrameHeightWithSpacing() * 6, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3);
    if (ImGui::BeginTable("scores", 4, flags, ImVec2(0, list_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("Score", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Area");
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < want.size(); ++i) {
            HighScore &e = want[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            index_cell(i);
            ImGui::TableNextColumn();
            char name[8] = {};
            std::snprintf(name, sizeof name, "%s", e.name.c_str());
            ImGui::SetNextItemWidth(60 * scale_);
            const auto letters = [](ImGuiInputTextCallbackData *d) {
                const std::string &ok = *static_cast<const std::string *>(d->UserData);
                if (d->EventChar >= 'a' && d->EventChar <= 'z') d->EventChar = static_cast<ImWchar>(d->EventChar - 'a' + 'A');
                return d->EventChar < 128 && ok.find(static_cast<char>(d->EventChar)) != std::string::npos ? 0 : 1;
            };
            if (ImGui::InputText("##name", name, 4, ImGuiInputTextFlags_CallbackCharFilter, letters, &high_scores_.letters)) {
                std::string n = name;
                while (n.size() < 3) n += ' ';
                if (n != e.name) {
                    e.name = n;
                    done = "A name changed.";
                }
            }
            item_tooltip("3 letters: A-Z, 0-9, . ! - or a space.");
            ImGui::TableNextColumn();
            int score = static_cast<int>(e.score);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputInt("##score", &score, 100, 1000)) {
                score = std::clamp(score, 0, 99999999);
                if (static_cast<u32>(score) != e.score) {
                    e.score = static_cast<u32>(score);
                    done = "A score changed.";
                }
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(70 * scale_);
            if (ImGui::BeginCombo("##area", area_name(e.area).c_str())) {
                std::vector<int> areas;
                for (const SceneInfo &sc : scenes)
                    if (std::find(areas.begin(), areas.end(), sc.id) == areas.end()) areas.push_back(sc.id);
                areas.push_back(high_scores_.all);
                for (const int a : areas)
                    if (ImGui::Selectable(area_name(a).c_str(), a == e.area) && a != e.area) {
                        e.area = a;
                        done = "An area changed.";
                    }
                ImGui::EndCombo();
            }
            item_tooltip("How far it got: a scene, or ALL past the last.");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    bool sorted = true;
    for (size_t i = 1; i < want.size(); ++i) sorted &= want[i - 1].score >= want[i].score;
    ImGui::BeginDisabled(sorted);
    if (ImGui::Button("Sort")) {
        std::stable_sort(want.begin(), want.end(), [](const HighScore &a, const HighScore &b) { return a.score > b.score; });
        done = "Sorted, the best first.";
    }
    ImGui::EndDisabled();
    item_tooltip(sorted ? "The best first, as the game needs them." : "Not in order: a game puts a new score in the wrong place.");
    ImGui::SameLine();
    // As the dump has it: the bytes this table's writes cover, back.
    ScriptWrites now;
    std::string error;
    bool changed = false;
    if (in.edit_high_scores(high_scores_.entries, now, error)) {
        const std::span<const u8> d = doc_.dumped_region("maincpu"), r = doc_.region("maincpu");
        for (const ScriptWrites::Write &w : now.writes)
            for (size_t b = 0; b < w.bytes.size(); ++b) changed |= w.address + b < d.size() && d[w.address + b] != r[w.address + b];
    }
    ImGui::BeginDisabled(!changed);
    if (ImGui::Button("As the game has it")) {
        const std::span<const u8> d = doc_.dumped_region("maincpu");
        doc_.begin_edit();
        for (const ScriptWrites::Write &w : now.writes)
            doc_.write_bytes("maincpu", w.address, std::span<const u8>(d.data() + w.address, w.bytes.size()));
        doc_.end_edit();
        if (doc_.take_bytes_changed()) rom_changed(0);
        message("The high score table is the game's again.");
    }
    ImGui::EndDisabled();
    if (!sorted) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "not in order");
    }
    if (!done.empty()) {
        ScriptWrites out;
        if (!in.edit_high_scores(want, out, error)) {
            message(error);
        } else {
            doc_.begin_edit();
            for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
            doc_.end_edit();
            if (doc_.take_bytes_changed()) rom_changed(0);
            message(done);
        }
    }
    ImGui::End();
}

void App::hold_lanes(const std::vector<std::string> &names, int frames) {
    const int at = timeline_.current();
    for (const std::string &name : names)
        for (size_t l = 0; l < kLanes.size(); ++l)
            if (kLanes[l].name == name) timeline_.set(static_cast<int>(l), at, at + frames, true);
    paused_ = false;
}

void App::debug_window() {
    ImGui::SetNextWindowSize(ImVec2(460 * scale_, 620 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Debug", &show_debug_)) {
        ImGui::End();
        return;
    }
    Inspect &in = doc_.inspect();
    if (debug_revision_ != doc_.revision()) {
        debug_revision_ = doc_.revision();
        debug_tools_ = in.debug_tools();
    }
    if (debug_tools_.empty()) {
        ImGui::TextWrapped("The debug tools are known for Blood Bros. for now.");
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("Tools for testing the game that its code keeps but never runs. Each one on is a patch: stubs in "
                       "the free space at the end of the program ROM, each called in place of one of the game's calls "
                       "(which it makes first). Off puts the game's bytes back.");
    // An always-on tool with controls of its own (the pause) takes the
    // Starts the others go in and out with.
    const DebugTool *starts = nullptr;
    for (const DebugTool &t : debug_tools_)
        if (t.on && t.enter.empty() && !t.controls.empty()) starts = &t;
    std::vector<bool> want;
    for (const DebugTool &t : debug_tools_) want.push_back(t.on);
    std::string done;
    const auto join = [](const std::vector<std::string> &v) {
        std::string s;
        for (const std::string &x : v) s += (s.empty() ? "" : " + ") + x;
        return s;
    };
    for (size_t i = 0; i < debug_tools_.size(); ++i) {
        const DebugTool &t = debug_tools_[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::Separator();
        ImGui::BeginDisabled(!t.found);
        bool on = t.on;
        if (ImGui::Checkbox(t.name.c_str(), &on)) {
            want[i] = on;
            done = t.name + (on ? " is patched in." : " is out: the game's bytes are back.");
        }
        ImGui::EndDisabled();
        if (!t.found) item_tooltip("This program hasn't got it, or the places its patch needs.");
        if (t.found && t.enter.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled(t.controls.empty() ? "(always on)" : "(in play)");
        }
        ImGui::Indent();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", t.about.c_str());
        ImGui::PopStyleColor();
        if (!t.controls.empty() && ImGui::TreeNode("Controls")) {
            if (ImGui::BeginTable("controls", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
                for (const auto &[control, does] : t.controls) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(control.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(does.c_str());
                }
                ImGui::EndTable();
            }
            ImGui::TreePop();
        }
        if (t.on && !t.enter.empty()) {
            constexpr int kHold = 10;
            if (ImGui::Button("Go in")) {
                hold_lanes(t.enter, kHold);
                message("Holding " + join(t.enter) + ": " + t.name + " comes once the fades are over.");
            }
            item_tooltip("Holds %s on the timeline from this frame, %d frames, and plays on. It works in play.",
                                  join(t.enter).c_str(), kHold);
            ImGui::SameLine();
            if (ImGui::Button("Leave")) {
                hold_lanes(t.leave, kHold);
                message("Holding " + join(t.leave) + ": a new one-player game at the scene.");
            }
            item_tooltip("Holds %s on the timeline from this frame, %d frames: a new one-player game at the scene.",
                                  join(t.leave).c_str(), kHold);
            if (starts) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "%s takes the Starts first", starts->name.c_str());
            }
        }
        ImGui::Unindent();
        ImGui::PopID();
    }
    if (!done.empty()) {
        ScriptWrites out;
        std::string error;
        if (!in.set_debug_tools(want, free_from(), out, error)) {
            message(error);
        } else {
            doc_.begin_edit();
            for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
            doc_.end_edit();
            if (doc_.take_bytes_changed()) rom_changed(0);
            message(done);
        }
    }
    ImGui::End();
}

bool App::fade_controls(Fade &f, bool in) {
    bool changed = false;
    changed |= ImGui::Checkbox("Cut", &f.cut);
    item_tooltip(in ? "No fade: the colours at once." : "No fade: black at once.");
    ImGui::BeginDisabled(f.cut);
    changed |= ImGui::Checkbox("Through grey", &f.grey);
    item_tooltip(in ? "From black to grey (each colour as bright as its brightest channel), then to the colours."
                             : "From the colours to grey (each colour as bright as its brightest channel), then to black.");
    ImGui::SameLine();
    ImGui::BeginDisabled(!f.grey);
    int ge = fade_every_index(f.grey_every);
    ImGui::SetNextItemWidth(120 * scale_);
    if (ImGui::Combo("##grey", &ge, kFadeEvery, 5)) {
        f.grey_every = 1 << ge;
        changed = true;
    }
    item_tooltip("A step of the grey part: each channel 1 nearer.");
    ImGui::EndDisabled();
    int ev = fade_every_index(f.every);
    ImGui::SetNextItemWidth(120 * scale_);
    if (ImGui::Combo(in ? "to the colours" : "to black", &ev, kFadeEvery, 5)) {
        f.every = 1 << ev;
        changed = true;
    }
    item_tooltip("A step: each channel 1 nearer (15 steps at most).");
    ImGui::EndDisabled();
    ImGui::TextDisabled("%d frames at most (%.2f s)", fade_frames(f), fade_frames(f) / doc_.game().video().refresh_hz);
    return changed;
}

void App::fade_cell(u32 call) {
    const Fades &fd = fades();
    const FadeRoutine *routine = nullptr;
    for (const FadeRoutine &r : fd.routines)
        if (std::find(r.calls.begin(), r.calls.end(), call) != r.calls.end()) routine = &r;
    const Fade *now = fd.of(call);
    if (!routine || !now) {
        ImGui::TextDisabled("?");
        return;
    }
    const bool own = std::any_of(fd.own.begin(), fd.own.end(), [&](const FadeCall &c) { return c.at == call; });
    ImGui::PushID(static_cast<int>(call));
    const std::string label = fade_summary(*now) + (own ? " *" : "");
    if (ImGui::SmallButton(label.c_str())) ImGui::OpenPopup("fade");
    item_tooltip("%s%s (call at %05x). Click to change this screen's.", routine->name.c_str(),
                          own ? ", a fade of its own" : ", as the routine fades", call);
    if (ImGui::BeginPopup("fade")) {
        ImGui::TextUnformatted(routine->name.c_str());
        Fade f = *now;
        std::string done;
        if (fade_controls(f, routine->in)) done = "This screen's " + std::string(routine->in ? "fade in" : "fade out") + " changed.";
        ImGui::BeginDisabled(!own);
        if (ImGui::Button("As the routine fades")) {
            f = routine->fade;
            done = "This screen fades as the routine does.";
        }
        ImGui::EndDisabled();
        item_tooltip("No fade of its own: as Fades has the routine.");
        if (!done.empty()) {
            Fades want = fd;
            std::erase_if(want.own, [&](const FadeCall &c) { return c.at == call; });
            if (!(f == routine->fade)) want.own.push_back({call, routine->routine, f});
            write_fades(want, done);
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void App::fades_window() {
    if (!ImGui::Begin("Fades", &show_fades_)) {
        ImGui::End();
        return;
    }
    const Fades fd = fades();
    if (fd.routines.empty()) {
        ImGui::TextWrapped("The fades are known for Blood Bros. for now.");
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("The game's fades of the palette, from black to the colours and from them to black. A step "
                       "moves each channel of each colour 1 nearer: 15 steps at most. As the game has them, they go "
                       "through grey first. Each call can have a fade of its own (Flow, Sequence).");
    std::string done;
    Fades want = fd;
    const double hz = doc_.game().video().refresh_hz;
    for (size_t k = 0; k < fd.routines.size(); ++k) {
        const FadeRoutine &r = fd.routines[k];
        ImGui::PushID(static_cast<int>(k));
        ImGui::SeparatorText(r.name.c_str());
        size_t own = 0;
        for (const FadeCall &c : fd.own) own += c.routine == r.routine;
        ImGui::TextDisabled("%05x, called from %zu places%s", r.routine, r.calls.size(),
                            own ? (", " + std::to_string(own) + " with fades of their own").c_str() : "");
        if (ImGui::IsItemHovered() && !r.calls.empty()) {
            std::string list;
            for (const u32 c : r.calls) {
                char buf[12];
                std::snprintf(buf, sizeof buf, "%s%05x", list.empty() ? "" : " ", c);
                list += buf;
            }
            ImGui::SetTooltip("%s", list.c_str());
        }
        Fade f = r.fade;
        if (fade_controls(f, r.in)) {
            want.routines[k].fade = f;
            done = r.name + " changed.";
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(r.fade == r.game);
        if (ImGui::Button("As the game has it")) {
            want.routines[k].fade = r.game;
            done = r.name + " is the game's again.";
        }
        ImGui::EndDisabled();
        // How it looks: the colours on Game now, faded as it fades.
        if (fade_preview_) {
            const std::vector<u16> words = doc_.inspect().palette_words();
            std::vector<u16> colours;
            for (const u16 w : words) {
                if ((w & 0xfff) && std::find(colours.begin(), colours.end(), w & 0xfff) == colours.end()) colours.push_back(w & 0xfff);
                if (colours.size() >= 48) break;
            }
            if (!colours.empty()) {
                // in: black (a beat), the fade, the colours (a beat); out the other way.
                const int len = fade_frames(r.fade), beat = 30;
                const int t = static_cast<int>(ImGui::GetTime() * hz) % (len + 2 * beat);
                const int at = std::clamp(t - beat, 0, len);
                std::vector<u16> shown(colours.size(), 0), target(colours.size());
                const auto grey = [](u16 c) {
                    const u16 m = std::max({static_cast<u16>(c & 15), static_cast<u16>(c >> 4 & 15), static_cast<u16>(c >> 8 & 15)});
                    return static_cast<u16>(m | m << 4 | m << 8);
                };
                const auto step = [](std::vector<u16> &v, const std::vector<u16> &to) {
                    bool moved = false;
                    for (size_t i = 0; i < v.size(); ++i)
                        for (int sh = 0; sh < 12; sh += 4) {
                            const int a = v[i] >> sh & 15, b = to[i] >> sh & 15;
                            if (a == b) continue;
                            v[i] = static_cast<u16>((v[i] & ~(15 << sh)) | ((a + (b > a ? 1 : -1)) << sh));
                            moved = true;
                        }
                    return moved;
                };
                if (!r.in) shown = colours;
                if (r.fade.cut) {
                    if (at > 0) shown = r.in ? colours : std::vector<u16>(colours.size(), 0);
                } else {
                    int frame = 0;
                    bool part2 = !r.fade.grey;
                    for (size_t i = 0; i < colours.size(); ++i) target[i] = part2 ? (r.in ? colours[i] : 0) : grey(colours[i]);
                    while (frame < at) {
                        ++frame;
                        const int every = part2 ? r.fade.every : r.fade.grey_every;
                        if (frame % every) continue;
                        if (!step(shown, target)) {
                            if (part2) break;
                            part2 = true;
                            for (size_t i = 0; i < colours.size(); ++i) target[i] = r.in ? colours[i] : 0;
                        }
                    }
                }
                ImDrawList *dl = ImGui::GetWindowDrawList();
                const float sw = 10 * scale_;
                const ImVec2 o = ImGui::GetCursorScreenPos();
                for (size_t i = 0; i < shown.size(); ++i) {
                    const u16 c = shown[i];
                    const ImU32 col = IM_COL32((c & 15) * 17, (c >> 4 & 15) * 17, (c >> 8 & 15) * 17, 255);
                    dl->AddRectFilled(ImVec2(o.x + sw * static_cast<float>(i), o.y), ImVec2(o.x + sw * static_cast<float>(i + 1), o.y + sw), col);
                }
                ImGui::Dummy(ImVec2(sw * static_cast<float>(shown.size()), sw));
            }
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    ImGui::Checkbox("Show how they look", &fade_preview_);
    item_tooltip("Each fade on the colours Game has now, over and over.");
    if (!done.empty()) write_fades(want, done);
    ImGui::End();
}

void App::write_fades(const Fades &want, const std::string &done) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().edit_fades(want, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) rom_changed(0);
    message(done);
}

void App::write_demos(const std::vector<DemoEdit> &demos, const std::string &done) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().edit_demos(demos, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) rom_changed(0);
    message(done);
}

void App::write_attract(const Attract &flow, const std::string &done) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().edit_attract(flow, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) rom_changed(0);
    message(done);
}

void App::start_recording() {
    Inspect &in = doc_.inspect();
    if (!in.record_demo(record_scene_, record_difficulty_)) {
        message("This game's demos can't be recorded.");
        return;
    }
    recording_ = Recording{record_scene_, record_difficulty_, timeline_.kept(), paused_};
    // A timeline of its own, from reset: no writes to RAM, no shield (the
    // demo plays without them), the DIP switches as they are.
    Timeline::Kept fresh;
    fresh.dips = timeline_.dips();
    timeline_.put_back(fresh);
    traced_.stale = true;
    go_to(0);
    paused_ = false;
    ImGui::SetWindowFocus("Game");
    message("Recording a demo of " + in.scenes()[static_cast<size_t>(record_scene_)].name +
            ": play it on Game as the scene fades in, then Stop and add (Flow > Demos).");
}

void App::stop_recording(bool add) {
    if (!recording_) return;
    Inspect &in = doc_.inspect();
    bool full = false;
    const std::vector<u8> data = in.recorded_demo(&full);
    const Recording r = *recording_;
    recording_.reset();
    in.record_demo(-1, 0);
    timeline_.put_back(r.kept);
    traced_.stale = true;
    go_to(r.kept.current);
    paused_ = r.paused;
    if (!add) {
        message("The demo wasn't added.");
        return;
    }
    const int frames = demo_frames(data);
    if (!frames) {
        message("Nothing was recorded: the demo hadn't begun.");
        return;
    }
    std::vector<DemoEdit> list;
    for (const DemoInfo &d : in.demos()) list.push_back({d.scene, d.difficulty, d.data, {}});
    list.push_back({r.scene, r.difficulty, 0, data});
    char what[96];
    std::snprintf(what, sizeof what, "%.1f s", frames / doc_.game().video().refresh_hz);
    write_demos(list, std::string(full ? "The recorder's room in RAM is full: added" : "Added") + " a demo of " +
                          in.scenes()[static_cast<size_t>(r.scene)].name + " (" + what + ") as demo " +
                          std::to_string(list.size()) + ".");
    demo_pick_ = static_cast<int>(list.size()) - 1;
}

const std::vector<SoundInfo> &App::sound_list() {
    if (sounds_revision_ != doc_.revision()) {
        sounds_revision_ = doc_.revision();
        sounds_ = doc_.inspect().sounds();
        samples_ = doc_.inspect().samples();
    }
    return sounds_;
}

const std::vector<TextString> &App::text_list() {
    if (texts_revision_ != doc_.revision()) {
        texts_revision_ = doc_.revision();
        texts_ = doc_.inspect().texts();
    }
    return texts_;
}

const std::vector<SpriteFrame> &App::frame_list() {
    if (frames_revision_ != doc_.revision()) {
        frames_revision_ = doc_.revision();
        frames_ = doc_.inspect().sprite_frames();
    }
    return frames_;
}

const std::vector<AnimationList> &App::animation_list() {
    if (animations_revision_ != doc_.revision()) {
        animations_revision_ = doc_.revision();
        animations_ = doc_.inspect().animations();
    }
    return animations_;
}

const SpriteFrame *App::frame_of(u32 number) {
    const std::vector<SpriteFrame> &list = frame_list();
    const auto it = std::lower_bound(list.begin(), list.end(), number,
                                     [](const SpriteFrame &f, u32 n) { return f.number < n; });
    return it != list.end() && it->number == number ? &*it : nullptr;
}

void App::write_frame(u32 number, const std::vector<FramePiece> &pieces, const char *done) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().edit_frame(number, pieces, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) rom_changed(0);
    if (done) {
        char text[128];
        std::snprintf(text, sizeof text, "Frame %x: %s.", number, done);
        message(text);
    }
}

void App::write_animation(int index, const std::vector<u32> &frames, int loop) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().edit_animation(index, frames, loop, out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) rom_changed(0);
    char text[96];
    std::snprintf(text, sizeof text, "Animation %d written.", index);
    message(text);
}

bool App::draw_frame(ImDrawList *dl, ImVec2 origin, float zoom, u32 frame, int colour, Texture &tex, int moved, int dx,
                     int dy) {
    std::vector<SpriteInfo> parts = doc_.inspect().frame_sprites(frame, static_cast<u32>(colour));
    if (parts.empty()) return false;
    if (moved >= 0 && moved < static_cast<int>(parts.size())) {
        parts[static_cast<size_t>(moved)].x += dx;
        parts[static_cast<size_t>(moved)].y += dy;
    }
    const SpritesPicture sp = sprites_picture(doc_, parts, pens());
    if (sp.picture.w <= 0 || sp.picture.h <= 0) return false;
    tex.update(renderer_, sp.picture.w, sp.picture.h, sp.picture.px.data());
    const ImVec2 a(origin.x + static_cast<float>(sp.x) * zoom, origin.y + static_cast<float>(sp.y) * zoom);
    add_pixels(dl, tex.id(), a, ImVec2(a.x + static_cast<float>(sp.picture.w) * zoom, a.y + static_cast<float>(sp.picture.h) * zoom));
    return true;
}

void App::frames_window() {
    ImGui::SetNextWindowSize(ImVec2(760 * scale_, 680 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Frames", &show_frames_, ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        return;
    }
    if (frame_list().empty()) {
        ImGui::TextWrapped("The frames list knows Blood Bros.' sprite frames for now.");
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("frames")) {
        if (ImGui::BeginTabItem("Frames", nullptr, to_frames_tab_ ? ImGuiTabItemFlags_SetSelected : 0)) {
            frame_tab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Animations", nullptr, to_animations_tab_ ? ImGuiTabItemFlags_SetSelected : 0)) {
            animation_tab();
            ImGui::EndTabItem();
        }
        to_frames_tab_ = to_animations_tab_ = false;
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void App::frame_tab() {
    const std::vector<SpriteFrame> list = frame_list();  // a copy: a write reads them again
    ImGui::SetNextItemWidth(90 * scale_);
    if (ImGui::InputTextWithHint("##find", "frame (hex)", frame_find_, sizeof frame_find_,
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsHexadecimal)) {
        const u32 n = static_cast<u32>(std::strtoul(frame_find_, nullptr, 16));
        if (frame_of(n)) {
            frame_pick_ = n;
            piece_pick_ = -1;
        } else {
            message("No such frame: they are 0-8ff and 1000-13ff.");
        }
    }
    item_tooltip("A frame's number, then Enter: it's picked.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120 * scale_);
    ImGui::SliderInt("Colour", &frame_colour_, 0, 15);
    item_tooltip("The colour the frames are shown in: an object's, which the game adds to each piece's.");
    ImGui::SameLine();
    ImGui::TextDisabled("%zu frames", list.size());

    const float list_w = 190 * scale_;
    ImGui::BeginChild("frame list", ImVec2(list_w, 0), ImGuiChildFlags_Borders);
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(list.size()));
    int picked_row = -1;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].number == frame_pick_) picked_row = static_cast<int>(i);
    if (picked_row >= 0) clip.IncludeItemByIndex(picked_row);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const SpriteFrame &f = list[static_cast<size_t>(i)];
            char label[48];
            if (f.pieces.empty()) std::snprintf(label, sizeof label, "%04x  -", f.number);
            else std::snprintf(label, sizeof label, "%04x  %zu piece%s%s", f.number, f.pieces.size(), f.pieces.size() > 1 ? "s" : "",
                               f.shared > 1 ? "  *" : "");
            if (f.pieces.empty()) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(label, f.number == frame_pick_)) {
                frame_pick_ = f.number;
                piece_pick_ = -1;
            }
            if (f.pieces.empty()) ImGui::PopStyleColor();
            if (f.number == frame_pick_ && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
        }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("frame", ImVec2(0, 0));
    const SpriteFrame *pf = frame_of(frame_pick_);
    if (!pf) {
        ImGui::EndChild();
        return;
    }
    const SpriteFrame f = *pf;
    std::vector<FramePiece> pieces = f.pieces;
    if (piece_pick_ >= static_cast<int>(pieces.size())) piece_pick_ = -1;
    ImGui::Text("Frame %x", f.number);
    ImGui::SameLine();
    ImGui::TextDisabled("%zu pieces at %05x (the table's long at %05x)%s", pieces.size(), f.record, f.entry,
                        f.shared > 1 ? "; frames share it" : "");
    if (f.shared > 1)
        item_tooltip("%d frames point at these pieces (an empty or spare number does). An edit gives this one "
                              "a copy of its own in free space.", f.shared);

    // The frame, (0, 0) its object's place; a piece dragged moves.
    constexpr float kHalf = 96;
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float side = std::max(2 * kHalf, std::min({room.x - 150 * scale_, room.y * 0.58f, 2 * kHalf * 3}));
    const float z = side / (2 * kHalf);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("canvas", ImVec2(side, side));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 origin(corner.x + side / 2, corner.y + side / 2 + side / 6);
    dl->AddRectFilled(corner, ImVec2(corner.x + side, corner.y + side), kBackdrop);
    dl->PushClipRect(corner, ImVec2(corner.x + side, corner.y + side), true);
    const int moving = piece_drag_ ? piece_drag_->piece : -1;
    draw_frame(dl, origin, z, f.number, frame_colour_, frame_tex_, moving, piece_drag_ ? piece_drag_->dx : 0,
               piece_drag_ ? piece_drag_->dy : 0);
    dl->AddLine(ImVec2(origin.x - 6 * scale_, origin.y), ImVec2(origin.x + 6 * scale_, origin.y), IM_COL32(255, 255, 255, 150));
    dl->AddLine(ImVec2(origin.x, origin.y - 6 * scale_), ImVec2(origin.x, origin.y + 6 * scale_), IM_COL32(255, 255, 255, 150));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int under = -1;
    for (size_t i = 0; i < pieces.size(); ++i) {
        const FramePiece &p = pieces[i];
        const int ox = static_cast<int>(i) == moving ? piece_drag_->dx : 0, oy = static_cast<int>(i) == moving ? piece_drag_->dy : 0;
        const ImVec2 a(origin.x + static_cast<float>(p.dx + ox) * z, origin.y + static_cast<float>(p.dy + oy) * z);
        const ImVec2 b(a.x + static_cast<float>(16 * p.w) * z, a.y + static_cast<float>(16 * p.h) * z);
        const bool picked = static_cast<int>(i) == piece_pick_;
        dl->AddRect(a, b, picked ? IM_COL32(255, 220, 0, 255) : IM_COL32(255, 64, 160, 140), 0, 0, picked ? 2.0f * scale_ : 1.0f);
        if (ImGui::IsItemHovered() && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y && under < 0)
            under = static_cast<int>(i);  // the first drawn on top
    }
    dl->PopClipRect();
    if (ImGui::IsItemActivated()) {
        piece_pick_ = under;
        if (under >= 0) piece_drag_ = PieceDrag{under, mouse, 0, 0};
    }
    if (piece_drag_) {
        const ImVec2 d(mouse.x - piece_drag_->from.x, mouse.y - piece_drag_->from.y);
        piece_drag_->dx = static_cast<int>(std::lround(d.x / z));
        piece_drag_->dy = static_cast<int>(std::lround(d.y / z));
        if (!ImGui::IsItemActive()) {
            const PieceDrag pd = *piece_drag_;
            piece_drag_.reset();
            if ((pd.dx || pd.dy) && pd.piece < static_cast<int>(pieces.size())) {
                pieces[static_cast<size_t>(pd.piece)].dx += pd.dx;
                pieces[static_cast<size_t>(pd.piece)].dy += pd.dy;
                write_frame(f.number, pieces, nullptr);
            }
        } else {
            ImGui::SetTooltip("piece %d: %+d, %+d", piece_drag_->piece + 1, piece_drag_->dx, piece_drag_->dy);
        }
    } else if (under >= 0) {
        const FramePiece &p = pieces[static_cast<size_t>(under)];
        ImGui::SetTooltip("piece %d: %dx%d tiles from %04x at %d, %d\ndrag: move it", under + 1, p.w, p.h, p.tile, p.dx, p.dy);
    }
    ImGui::SameLine();
    ImGui::BeginGroup();
    const auto button = [&](const char *label, bool on, const char *tip) {
        ImGui::BeginDisabled(!on);
        const bool b = ImGui::Button(label);
        ImGui::EndDisabled();
        item_tooltip("%s", tip);
        return b;
    };
    const bool one = piece_pick_ >= 0;
    if (button("Add piece", pieces.size() < 64, "A piece after the one picked (a copy of it), else a 2x2 one at 0, 0.")) {
        FramePiece n;
        n.w = n.h = 2;
        if (one) {
            n = pieces[static_cast<size_t>(piece_pick_)];
            n.dx += 16 * n.w;
        }
        const size_t at = one ? static_cast<size_t>(piece_pick_) + 1 : pieces.size();
        pieces.insert(pieces.begin() + static_cast<long>(at), n);
        piece_pick_ = static_cast<int>(at);
        write_frame(f.number, pieces, "a piece added");
    }
    if (button("Delete piece", one, "The piece picked goes.")) {
        pieces.erase(pieces.begin() + piece_pick_);
        piece_pick_ = -1;
        write_frame(f.number, pieces, "a piece taken out");
    }
    if (button("Up", one && piece_pick_ > 0, "Drawn over the piece before it.")) {
        std::swap(pieces[static_cast<size_t>(piece_pick_)], pieces[static_cast<size_t>(piece_pick_ - 1)]);
        --piece_pick_;
        write_frame(f.number, pieces, nullptr);
    }
    ImGui::SameLine();
    if (button("Down", one && piece_pick_ + 1 < static_cast<int>(pieces.size()), "Drawn under the piece after it.")) {
        std::swap(pieces[static_cast<size_t>(piece_pick_)], pieces[static_cast<size_t>(piece_pick_ + 1)]);
        ++piece_pick_;
        write_frame(f.number, pieces, nullptr);
    }
    if (button("Open tiles", one, "The picked piece's tiles in the Editor, to draw.")) {
        const std::vector<SpriteInfo> parts = doc_.inspect().frame_sprites(f.number, static_cast<u32>(frame_colour_));
        if (piece_pick_ < static_cast<int>(parts.size())) pick_sprite(parts[static_cast<size_t>(piece_pick_)], false);
    }
    if (button("Clear", !pieces.empty(), "The frame draws nothing.")) {
        piece_pick_ = -1;
        write_frame(f.number, {}, "cleared");
    }
    ImGui::SetNextItemWidth(70 * scale_);
    ImGui::InputTextWithHint("##copy", "frame", frame_copy_, sizeof frame_copy_, ImGuiInputTextFlags_CharsHexadecimal);
    ImGui::SameLine();
    if (button("Copy in", frame_copy_[0] != 0, "That frame's pieces, in place of this one's.")) {
        const u32 from = static_cast<u32>(std::strtoul(frame_copy_, nullptr, 16));
        if (const SpriteFrame *src = frame_of(from)) {
            piece_pick_ = -1;
            write_frame(f.number, src->pieces, "copied in");
        } else {
            message("No such frame to copy.");
        }
    }
    ImGui::EndGroup();

    // The pieces, the first drawn on top.
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit |
                                  ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("pieces", 9, flags, ImVec2(0, std::max(120.0f * scale_, ImGui::GetContentRegionAvail().y)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char *c : {"#", "X", "Y", "W", "H", "Tile", "Colour", "Flip", "Behind"}) ImGui::TableSetupColumn(c);
        ImGui::TableHeadersRow();
        bool changed = false;
        for (size_t i = 0; i < pieces.size(); ++i) {
            FramePiece &p = pieces[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char n[24];
            std::snprintf(n, sizeof n, "%zu", i + 1);
            if (ImGui::Selectable(n, piece_pick_ == static_cast<int>(i))) piece_pick_ = static_cast<int>(i);
            const auto number = [&](const char *id, int &v, int lo, int hi, int step) {
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth((hi > 255 ? 84 : 66) * scale_);
                int x = v;
                if (ImGui::InputInt(id, &x, step, step * 4, ImGuiInputTextFlags_EnterReturnsTrue)) {
                    x = std::clamp(x, lo, hi);
                    if (x != v) {
                        v = x;
                        changed = true;
                        piece_pick_ = static_cast<int>(i);
                    }
                }
            };
            number("##x", p.dx, -32768, 32767, 1);
            number("##y", p.dy, -32768, 32767, 1);
            number("##w", p.w, 1, 8, 1);
            number("##h", p.h, 1, 8, 1);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(60 * scale_);
            char tile[8];
            std::snprintf(tile, sizeof tile, "%04x", p.tile);
            if (ImGui::InputText("##tile", tile, sizeof tile, ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_EnterReturnsTrue)) {
                // Past the tiles there are (1fff, 3fff in native mode): refused with why.
                const u32 t = static_cast<u32>(std::strtoul(tile, nullptr, 16)) & 0xffff;
                if (t != p.tile) {
                    p.tile = t;
                    changed = true;
                }
            }
            item_tooltip("Its first tile (hex, up to 1fff; 3fff in native mode); the others follow down each column.");
            number("##c", p.colour, 0, 15, 1);
            ImGui::TableNextColumn();
            changed |= ImGui::Checkbox("X##fx", &p.flip_x);
            ImGui::SameLine();
            changed |= ImGui::Checkbox("Y##fy", &p.flip_y);
            ImGui::TableNextColumn();
            changed |= ImGui::Checkbox("##behind", &p.behind);
            item_tooltip("Drawn behind the foreground layer.");
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (changed) write_frame(f.number, pieces, nullptr);
    }
    ImGui::EndChild();
}

void App::animation_tab() {
    const std::vector<AnimationList> list = animation_list();
    if (list.empty()) {
        ImGui::TextWrapped("The animation lists weren't found in this program.");
        return;
    }
    ImGui::SetNextItemWidth(110 * scale_);
    ImGui::InputTextWithHint("##find", "with frame (hex)", anim_find_, sizeof anim_find_, ImGuiInputTextFlags_CharsHexadecimal);
    item_tooltip("Only the animations that show this frame.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140 * scale_);
    ImGui::SliderInt("Frames a step", &anim_speed_, 1, 60);
    item_tooltip("How long each frame shows in the preview. In the game the object's code sets it (its slot's +11).");
    ImGui::SameLine();
    ImGui::TextDisabled("%zu animations", list.size());
    const u32 with = anim_find_[0] ? static_cast<u32>(std::strtoul(anim_find_, nullptr, 16)) : 0;

    ImGui::BeginChild("anim list", ImVec2(230 * scale_, 0), ImGuiChildFlags_Borders);
    std::vector<int> shown;
    for (size_t i = 0; i < list.size(); ++i)
        if (!with || std::find(list[i].frames.begin(), list[i].frames.end(), with) != list[i].frames.end())
            shown.push_back(static_cast<int>(i));
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(shown.size()));
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r) {
            const int i = shown[static_cast<size_t>(r)];
            const AnimationList &a = list[static_cast<size_t>(i)];
            char label[64];
            std::snprintf(label, sizeof label, "%3d  %05x  %zu frame%s, %s", i, a.address, a.frames.size(),
                          a.frames.size() > 1 ? "s" : "", a.loop == -1 ? "stops" : "loops");
            if (ImGui::Selectable(label, anim_pick_ == i)) anim_pick_ = i;
        }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("anim", ImVec2(0, 0));
    if (anim_pick_ < 0 || anim_pick_ >= static_cast<int>(list.size())) anim_pick_ = 0;
    const AnimationList &a = list[static_cast<size_t>(anim_pick_)];
    ImGui::Text("Animation %d", anim_pick_);
    ImGui::SameLine();
    ImGui::TextDisabled("at %05x, %zu frames; colour %d", a.address, a.frames.size(), a.colour);
    // The preview: the frames one after another as the game steps them.
    const int steps = static_cast<int>(a.frames.size());
    const int ticks = static_cast<int>(ImGui::GetTime() * 60.0) / std::max(anim_speed_, 1);
    int step = 0;
    if (a.loop >= 0 && steps > 0) {
        const int lead = a.loop, cycle = steps - a.loop;
        step = ticks < lead ? ticks : lead + (ticks - lead) % std::max(cycle, 1);
    } else {
        step = ticks % (steps + 2);  // stops on its last a while, then again
        step = std::min(step, steps - 1);
    }
    constexpr float kHalf = 80;
    const float side = 2 * kHalf * 2.0f * scale_;
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(corner, ImVec2(corner.x + side, corner.y + side), kBackdrop);
    dl->PushClipRect(corner, ImVec2(corner.x + side, corner.y + side), true);
    const ImVec2 origin(corner.x + side / 2, corner.y + side * 0.7f);
    draw_frame(dl, origin, 2.0f * scale_, a.frames[static_cast<size_t>(step)], a.colour ? a.colour : frame_colour_, anim_tex_);
    dl->PopClipRect();
    // Its frames: a click opens one in the Frames tab.
    ImGui::TextDisabled("Its frames (click one to edit it):");
    for (size_t i = 0; i < a.frames.size(); ++i) {
        if (i) ImGui::SameLine();
        char b[24];
        std::snprintf(b, sizeof b, "%x##%zu", a.frames[i], i);
        const bool now = static_cast<int>(i) == step;
        if (now) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton(b)) {
            frame_pick_ = a.frames[i];
            piece_pick_ = -1;
            to_frames_tab_ = true;
        }
        if (now) ImGui::PopStyleColor();
        if (ImGui::GetContentRegionAvail().x < 60 * scale_) ImGui::NewLine();
    }
    // Typed over: its frames, hex, and where it goes after its last.
    std::string typed;
    for (u32 fr : a.frames) {
        char w[8];
        std::snprintf(w, sizeof w, "%s%x", typed.empty() ? "" : " ", fr);
        typed += w;
    }
    const auto typing = anim_typing_.find(anim_pick_);
    static char buf[1024];
    std::snprintf(buf, sizeof buf, "%s", typing != anim_typing_.end() ? typing->second.c_str() : typed.c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool enter = ImGui::InputText("##frames", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue);
    item_tooltip("Its frames (hex), as many as it has or fewer, then Enter: the lists sit one after another, "
                          "so it can't grow.");
    const auto parse = [&](const char *text, std::vector<u32> &out) {
        out.clear();
        for (const char *c = text; *c;) {
            while (*c == ' ' || *c == ',') ++c;
            if (!*c) break;
            char *e = nullptr;
            const unsigned long v = std::strtoul(c, &e, 16);
            if (e == c) return false;
            out.push_back(static_cast<u32>(v));
            c = e;
        }
        return !out.empty();
    };
    if (enter) {
        anim_typing_.erase(anim_pick_);
        std::vector<u32> frames;
        if (!parse(buf, frames)) message("Frames are hex numbers with spaces between.");
        else if (frames != a.frames) write_animation(anim_pick_, frames, std::min(a.loop, static_cast<int>(frames.size()) - 1));
    } else if (ImGui::IsItemActive()) {
        if (typed != buf) anim_typing_[anim_pick_] = buf;
        else anim_typing_.erase(anim_pick_);
    } else if (ImGui::IsItemDeactivated()) {
        anim_typing_.erase(anim_pick_);
    }
    // After its last: it stops there, or goes back to one of its frames.
    std::string current = a.loop == -1 ? "stops on its last" : a.loop == -2 ? "goes on in another list" : "";
    if (a.loop >= 0) current = "back to frame " + std::to_string(a.loop + 1);
    ImGui::SetNextItemWidth(220 * scale_);
    if (ImGui::BeginCombo("After its last", current.c_str())) {
        if (ImGui::Selectable("stops on its last", a.loop == -1) && a.loop != -1) write_animation(anim_pick_, a.frames, -1);
        if (a.loop_to && ImGui::Selectable("goes on in another list", a.loop == -2) && a.loop != -2)
            write_animation(anim_pick_, a.frames, -2);
        for (size_t i = 0; i < a.frames.size(); ++i) {
            char l[48];
            std::snprintf(l, sizeof l, "back to frame %zu (%x)", i + 1, a.frames[i]);
            if (ImGui::Selectable(l, a.loop == static_cast<int>(i)) && a.loop != static_cast<int>(i))
                write_animation(anim_pick_, a.frames, static_cast<int>(i));
        }
        ImGui::EndCombo();
    }
    ImGui::EndChild();
}

const Hud &App::hud_parts() {
    if (hud_revision_ != doc_.revision()) {
        hud_revision_ = doc_.revision();
        hud_ = doc_.inspect().hud();
    }
    return hud_;
}

void App::move_hud_part(int part, int row, int column) {
    const Hud &hud = hud_parts();
    if (part < 0 || part >= static_cast<int>(hud.parts.size())) return;
    const std::string name = hud.parts[static_cast<size_t>(part)].name;
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().move_hud(part, row, column, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) rom_changed(0);
    char done[128];
    std::snprintf(done, sizeof done, "%s moved to row %d, column %d.", name.c_str(), row, column);
    message(done);
}

bool App::hud_boxes(ImVec2 origin, float sx, float sy) {
    const Hud &hud = hud_parts();
    if (hud.parts.empty()) {
        hud_drag_.reset();
        return false;
    }
    const ImGuiID on = ImGui::GetItemID();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float cw = static_cast<float>(hud.cell) * sx, ch = static_cast<float>(hud.cell) * sy;
    const auto corner = [&](int row, int column) {
        return ImVec2(origin.x + static_cast<float>(column) * cw, origin.y + static_cast<float>(row - hud.first_row) * ch);
    };
    const int mc = static_cast<int>(std::floor((mouse.x - origin.x) / cw));
    const int mr = static_cast<int>(std::floor((mouse.y - origin.y) / ch)) + hud.first_row;
    const bool mine = hud_drag_ && hud_drag_->on == on;
    int under = -1;
    for (size_t i = 0; i < hud.parts.size(); ++i) {
        const HudPart &p = hud.parts[i];
        const bool dragged = hud_drag_ && hud_drag_->part == static_cast<int>(i), picked = hud_pick_ == static_cast<int>(i);
        const ImVec2 a = corner(p.row, p.column), b(a.x + static_cast<float>(p.w) * cw, a.y + static_cast<float>(p.h) * ch);
        dl->AddRect(a, b, dragged ? IM_COL32(150, 150, 150, 180) : picked ? IM_COL32(255, 220, 0, 255) : IM_COL32(80, 230, 140, 230),
                    0, 0, picked && !dragged ? 2.0f * scale_ : 1.0f * scale_);
        if (ImGui::IsItemHovered() && mr >= p.row && mr < p.row + p.h && mc >= p.column && mc < p.column + p.w)
            under = static_cast<int>(i);
    }
    if (!hud_drag_ && under >= 0 && ImGui::IsItemActivated()) {
        const HudPart &p = hud.parts[static_cast<size_t>(under)];
        hud_drag_ = HudDrag{under, mr - p.row, mc - p.column, on};
        hud_pick_ = under;
        return true;
    }
    if (mine) {
        const HudPart &p = hud.parts[static_cast<size_t>(hud_drag_->part)];
        const int row = std::clamp(mr - hud_drag_->row, hud.first_row, hud.last_row - p.h + 1);
        const int column = std::clamp(mc - hud_drag_->column, 0, hud.columns - p.w);
        const ImVec2 a = corner(row, column), b(a.x + static_cast<float>(p.w) * cw, a.y + static_cast<float>(p.h) * ch);
        dl->AddRectFilled(a, b, IM_COL32(80, 230, 140, 70));
        dl->AddRect(a, b, IM_COL32(80, 230, 140, 255), 0, 0, 2.0f * scale_);
        ImGui::SetTooltip("%s: row %d, column %d\nlet go: the program draws it there", p.name.c_str(), row, column);
        if (!ImGui::IsItemActive()) {
            const int part = hud_drag_->part;
            hud_drag_.reset();
            if (row != p.row || column != p.column) move_hud_part(part, row, column);
        }
        return true;
    }
    if (under >= 0) {
        const HudPart &p = hud.parts[static_cast<size_t>(under)];
        ImGui::SetTooltip("%s: row %d, column %d, %d by %d characters\n%s\ndrag: move it", p.name.c_str(), p.row, p.column,
                          p.w, p.h, p.about.c_str());
        return true;
    }
    return false;
}

void App::move_text_to(u32 address, int row, int column) {
    ScriptWrites out;
    std::string error;
    if (!doc_.inspect().move_text(address, row, column, out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) rom_changed(0);
    char done[128];
    std::snprintf(done, sizeof done, "The text at %05x moved to row %d, column %d.", address, row, column);
    message(done);
}

bool App::text_boxes(ImVec2 origin, float sx, float sy) {
    const Hud &hud = hud_parts();
    const std::vector<TileLayer> layers = doc_.inspect().tile_layers();
    int layer = -1;
    for (size_t i = 0; i < layers.size(); ++i)
        if (layers[i].name == "Text") layer = static_cast<int>(i);
    if (hud.parts.empty() || layer < 0) {
        text_drag_.reset();
        return false;
    }
    const int columns = hud.columns, rows = layers[static_cast<size_t>(layer)].rows;
    // The texts with a place, one for each place: the one the text RAM holds now.
    struct Box {
        const TextString *text;
        int length;
    };
    std::vector<Box> boxes;
    std::set<u32> places;
    for (const TextString &t : text_list()) {
        if (!t.place || t.row < 0 || places.count(t.place)) continue;
        // On screen: 3 of 4 of its letters (not spaces) there at least, as
        // something else may be drawn over a few (the title's logo).
        int length = 0, letters = 0, there = 0;
        for (u8 b : t.bytes) {
            if (b <= 0x0f) continue;
            const int at = t.row * columns + t.column + length++;
            if (b == 0x20) continue;
            ++letters;
            if (at / columns < rows && doc_.inspect().cell(layer, at % columns, at / columns).code == b) ++there;
        }
        if (!letters || there * 4 < letters * 3) continue;
        places.insert(t.place);
        boxes.push_back({&t, length});
    }
    const ImGuiID on = ImGui::GetItemID();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float cw = static_cast<float>(hud.cell) * sx, ch = static_cast<float>(hud.cell) * sy;
    const int mc = static_cast<int>(std::floor((mouse.x - origin.x) / cw));
    const int mr = static_cast<int>(std::floor((mouse.y - origin.y) / ch)) + hud.first_row;
    // A text from `row`, `column` on, `length` characters: a box on each row it's on.
    const auto draw = [&](int row, int column, int length, ImU32 colour, float thick, bool fill) {
        for (int at = row * columns + column, end = at + length; at < end;) {
            const int r = at / columns, c = at % columns, n = std::min(end - at, columns - c);
            const ImVec2 a(origin.x + static_cast<float>(c) * cw, origin.y + static_cast<float>(r - hud.first_row) * ch);
            const ImVec2 b(a.x + static_cast<float>(n) * cw, a.y + ch);
            if (fill) dl->AddRectFilled(a, b, IM_COL32(120, 180, 255, 70));
            dl->AddRect(a, b, colour, 0, 0, thick);
            at += n;
        }
    };
    const auto inside = [&](const Box &b) {
        const int at = mr * columns + mc, first = b.text->row * columns + b.text->column;
        return mc >= 0 && mc < columns && at >= first && at < first + b.length ? at - first : -1;
    };
    const bool mine = text_drag_ && text_drag_->on == on;
    int under = -1, grab = -1;
    for (size_t i = 0; i < boxes.size(); ++i) {
        const Box &b = boxes[i];
        const bool dragged = mine && text_drag_->address == b.text->address;
        draw(b.text->row, b.text->column, b.length,
             dragged ? IM_COL32(150, 150, 150, 180) : text_pick_ == b.text->address ? IM_COL32(255, 220, 0, 255)
                                                                                    : IM_COL32(120, 180, 255, 230),
             1.0f * scale_, false);
        if (ImGui::IsItemHovered() && under < 0)
            if (const int g = inside(b); g >= 0) under = static_cast<int>(i), grab = g;
    }
    if (!text_drag_ && under >= 0 && ImGui::IsItemActivated()) {
        text_drag_ = TextDrag{boxes[static_cast<size_t>(under)].text->address, grab, on};
        text_pick_ = text_drag_->address;
        return true;
    }
    if (mine) {
        const auto it = std::find_if(boxes.begin(), boxes.end(), [&](const Box &b) { return b.text->address == text_drag_->address; });
        if (it == boxes.end()) {
            if (!ImGui::IsItemActive()) text_drag_.reset();
            return true;
        }
        // Where the grabbed character goes; the text from there, kept on screen.
        const int length = it->length, span = std::min(length, columns);
        const int lines = (length + columns - 1) / columns;
        int start = mr * columns + mc - text_drag_->grab;
        int row = std::clamp(start / columns, hud.first_row, hud.last_row - lines + 1);
        int column = std::clamp(start - (start / columns) * columns, 0, columns - span);
        if (start < 0) column = 0;
        draw(row, column, length, IM_COL32(120, 180, 255, 255), 2.0f * scale_, true);
        ImGui::SetTooltip("%05x: row %d, column %d\nlet go: the program prints it there", it->text->address, row, column);
        if (!ImGui::IsItemActive()) {
            const TextString t = *it->text;
            text_drag_.reset();
            if (row != t.row || column != t.column) move_text_to(t.address, row, column);
        }
        return true;
    }
    if (under >= 0) {
        const TextString &t = *boxes[static_cast<size_t>(under)].text;
        ImGui::SetTooltip("%05x: row %d, column %d, %d characters\nprinted from the long at %05x\ndrag: move it", t.address,
                          t.row, t.column, boxes[static_cast<size_t>(under)].length, t.place + 2);
        return true;
    }
    return false;
}

void App::hud_window() {
    ImGui::SetNextWindowSize(ImVec2(560 * scale_, 640 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("HUD", &show_hud_, ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        return;
    }
    const Hud hud = hud_parts();  // a copy: a move reads it again
    if (hud.parts.empty()) {
        ImGui::TextWrapped("The HUD list knows Blood Bros.' HUD for now.");
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("The parts of the HUD the program draws on the text layer, by the character (%d columns; "
                       "rows %d to %d are on screen). Set a part's row and column, or drag its box (below, or on "
                       "Game with HUD on): the program draws it there from then on. A part can't cover another.",
                       hud.columns, hud.first_row, hud.last_row);
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("hud", 5, flags)) {
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("Part");
        ImGui::TableSetupColumn("Row");
        ImGui::TableSetupColumn("Column");
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < hud.parts.size(); ++i) {
            const HudPart &p = hud.parts[i];
            const int n = static_cast<int>(i);
            ImGui::PushID(n);
            ImGui::TableNextRow();
            index_cell(i);
            ImGui::TableNextColumn();
            if (ImGui::Selectable(p.name.c_str(), hud_pick_ == n)) hud_pick_ = hud_pick_ == n ? -1 : n;
            if (ImGui::BeginItemTooltip()) {
                ImGui::TextUnformatted(p.about.c_str());
                std::string at = "Its places in the program:";
                for (u32 a : p.places) {
                    char t[16];
                    std::snprintf(t, sizeof t, " %05x", a);
                    at += t;
                }
                ImGui::TextDisabled("%s", at.c_str());
                ImGui::EndTooltip();
            }
            int row = p.row, column = p.column;
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(90 * scale_);
            if (ImGui::InputInt("##row", &row, 1, 4, ImGuiInputTextFlags_EnterReturnsTrue) && row != p.row) {
                hud_pick_ = n;
                move_hud_part(n, row, p.column);
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(90 * scale_);
            if (ImGui::InputInt("##column", &column, 1, 4, ImGuiInputTextFlags_EnterReturnsTrue) && column != p.column) {
                hud_pick_ = n;
                move_hud_part(n, p.row, column);
            }
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%d by %d", p.w, p.h);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    // The screen as Game has it now, the parts over it.
    const Game &game = doc_.game();
    const VideoInfo v = game.video();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float z = std::max(1.0f, std::floor(avail / static_cast<float>(v.width)));
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + static_cast<float>(v.width) * z, a.y + static_cast<float>(v.height) * z);
    ImGui::InvisibleButton("screen", ImVec2(b.x - a.x, b.y - a.y));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, IM_COL32(12, 12, 16, 255));
    if (game_tex_) add_pixels(dl, game_tex_.id(), a, b);
    dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 90));
    hud_boxes(a, z, z);
    ImGui::End();
}

void App::draw_text(const std::vector<u8> &bytes, int column) {
    constexpr int kColumns = 32;
    const std::vector<TextFont> fonts = doc_.inspect().fonts();
    const int bank = fonts.empty() ? 0 : fonts.front().bank;
    const GfxBank &b = doc_.banks()[static_cast<size_t>(bank)];
    const int tw = b.layout.width, th = b.layout.height;
    int chars = std::max(column, 0);
    for (u8 c : bytes) chars += c > 0x0f;
    const int rows = std::max(1, (chars + kColumns - 1) / kColumns);
    text_w_ = kColumns * tw;
    text_h_ = rows * th;
    text_px_.assign(static_cast<size_t>(text_w_) * text_h_, kBackdrop);
    u32 colour = 0;
    int at = std::max(column, 0);
    for (u8 c : bytes) {
        if (c <= 0x0f) {
            colour = c;
            continue;
        }
        const int x = (at % kColumns) * tw, y = (at / kColumns) * th;
        if (c < b.count) tile_pixels(bank, c, std::min(colour, b.colours - 1), &text_px_[static_cast<size_t>(y) * text_w_ + x], text_w_, true);
        ++at;
    }
}

void App::write_text(const TextString &t, const std::string &typed) {
    std::vector<u8> bytes;
    std::string error;
    if (!text_bytes(typed, bytes, error)) {
        message(error);
        return;
    }
    if (bytes == t.bytes) return;
    ScriptWrites out;
    if (!doc_.inspect().edit_text(t.address, bytes, free_from(), out, error)) {
        message(error);
        return;
    }
    doc_.begin_edit();
    for (const ScriptWrites::Write &w : out.writes) doc_.write_bytes("maincpu", w.address, w.bytes);
    doc_.end_edit();
    if (doc_.take_bytes_changed()) rom_changed(0);
    char done[96];
    if (bytes.size() > static_cast<size_t>(t.room))
        std::snprintf(done, sizeof done, "The text at %05x is longer than its room: it went into free space.", t.address);
    else
        std::snprintf(done, sizeof done, "The text at %05x written.", t.address);
    message(done);
}

void App::texts_window() {
    ImGui::SetNextWindowSize(ImVec2(640 * scale_, 520 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Texts", &show_texts_, ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        return;
    }
    const std::vector<TextString> list = text_list();  // a copy: a write reads them again
    if (list.empty()) {
        ImGui::TextWrapped("The text list knows Blood Bros.' text printer for now.");
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("%zu texts the program prints", list.size());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200 * scale_);
    ImGui::InputTextWithHint("##find", "find", text_find_, sizeof text_find_);
    ImGui::TextWrapped("Type over a text and press Enter to write it (Esc leaves it as it was). {0} to {f} set the "
                       "colour of what comes after; {a0} is a character by its code (a0-fe: the bold letters). "
                       "Only ASCII letters: the fonts have no others. A text longer than its room moves into free "
                       "space where the program's pointers at it can follow.");
    std::string find = text_find_;
    for (char &c : find) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    // The room left over the picked text's picture and its row and column.
    const float below = static_cast<float>(text_h_) * 2.0f * scale_ + 3.0f * ImGui::GetFrameHeightWithSpacing();
    const float list_h = std::max(160.0f * scale_, ImGui::GetContentRegionAvail().y - below);
    size_t row = 0;
    if (ImGui::BeginTable("texts", 5, flags, ImVec2(0, list_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("Address");
        ImGui::TableSetupColumn("On screen");
        ImGui::TableSetupColumn("Text", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Bytes");
        ImGui::TableHeadersRow();
        static char buf[8192];
        for (const TextString &t : list) {
            const auto typing = text_typing_.find(t.address);
            const std::string stored = text_typed(t.bytes);
            const std::string shown = typing != text_typing_.end() ? typing->second : stored;
            // Found by the text as it is in the ROM: one being typed over
            // stays in the list whatever is typed.
            if (!find.empty() && typing == text_typing_.end()) {
                std::string low = stored;
                for (char &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (low.find(find) == std::string::npos) continue;
            }
            ImGui::PushID(static_cast<int>(t.address));
            ImGui::TableNextRow();
            index_cell(row++);
            ImGui::TableNextColumn();
            char address[16];
            std::snprintf(address, sizeof address, "%05x", t.address);
            if (ImGui::Selectable(address, text_pick_ == t.address)) text_pick_ = t.address;
            if (ImGui::BeginItemTooltip()) {
                std::string at = "Pointed at from:";
                for (u32 u : t.used_at) {
                    char a[16];
                    std::snprintf(a, sizeof a, " %05x", u);
                    at += a;
                }
                ImGui::TextUnformatted(t.used_at.empty() ? "In a table: the program picks it by its place there." : at.c_str());
                if (!t.what.empty()) ImGui::TextUnformatted(t.what.c_str());
                ImGui::EndTooltip();
            }
            ImGui::TableNextColumn();
            if (t.row >= 0) ImGui::Text("row %d, column %d", t.row, t.column);
            else ImGui::TextDisabled("after the text before");
            ImGui::TableNextColumn();
            std::snprintf(buf, sizeof buf, "%s", shown.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool typed = typing != text_typing_.end();
            if (typed) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
            const bool enter = ImGui::InputText("##text", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue);
            if (typed) ImGui::PopStyleColor();
            if (ImGui::IsItemActivated()) text_pick_ = t.address;
            if (enter) {
                text_typing_.erase(t.address);
                write_text(t, buf);
            } else if (ImGui::IsItemActive()) {
                if (buf != stored) text_typing_[t.address] = buf;
                else text_typing_.erase(t.address);
            } else {
                text_typing_.erase(t.address);  // left without Enter: as it was
            }
            ImGui::TableNextColumn();
            const int n = static_cast<int>(t.bytes.size());
            ImGui::Text("%d of %d", n, t.room);
            if (t.movable) {
                ImGui::SameLine();
                ImGui::TextDisabled("+");
            }
            item_tooltip(t.movable ? "Its bytes, of the room it has where it is. Longer, it moves into free space."
                                            : "Its bytes, of the room it has: it can't move (the program points at it "
                                              "in a way that can't follow, or picks it in a table).");
            ImGui::PopID();
        }
        if (!row) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(3);
            ImGui::TextWrapped("No text has \"%s\". These are the texts the program's text printer prints; the words "
                               "of the HUD (CREDIT, the scores) are in the HUD window.", text_find_);
        }
        ImGui::EndTable();
    }
    // The text picked, as the game prints it (what's typed, if it reads).
    const auto pick = std::find_if(list.begin(), list.end(), [&](const TextString &t) { return t.address == text_pick_; });
    if (pick != list.end()) {
        std::vector<u8> bytes = pick->bytes;
        std::string error;
        const auto typing = text_typing_.find(pick->address);
        if (typing != text_typing_.end() && !text_bytes(typing->second, bytes, error)) bytes = pick->bytes;
        draw_text(bytes, pick->column);
        text_tex_.update(renderer_, text_w_, text_h_, text_px_.data());
        if (!error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", error.c_str());
        else ImGui::TextDisabled("%05x as the game prints it%s", pick->address,
                                 typing != text_typing_.end() ? " (as typed, not yet written)" : "");
        const float z = 2.0f * scale_;
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(static_cast<float>(text_w_) * z, static_cast<float>(text_h_) * z));
        add_pixels(ImGui::GetWindowDrawList(), text_tex_.id(), a,
                   ImVec2(a.x + static_cast<float>(text_w_) * z, a.y + static_cast<float>(text_h_) * z));
        if (pick->place && pick->row >= 0) {
            if (text_move_of_ != pick->address) {
                text_move_of_ = pick->address;
                text_move_[0] = pick->row;
                text_move_[1] = pick->column;
            }
            ImGui::SetNextItemWidth(160 * scale_);
            ImGui::InputInt2("Row, column", text_move_);
            item_tooltip("Where it's printed from, in characters of the text layer (32 a row; rows %d-%d are on "
                                  "screen). The long at %05x has it.", hud_parts().first_row, hud_parts().last_row,
                                  pick->place + 2);
            ImGui::SameLine();
            ImGui::BeginDisabled(text_move_[0] == pick->row && text_move_[1] == pick->column);
            if (ImGui::Button("Move")) move_text_to(pick->address, text_move_[0], text_move_[1]);
            ImGui::EndDisabled();
        } else {
            ImGui::TextDisabled(pick->row < 0 ? "It goes on where the text before it ended: move that one."
                                              : "The program puts it where it goes in a way the editor can't change.");
        }
    } else {
        ImGui::TextDisabled("Pick a text to see it as the game prints it.");
    }
    ImGui::End();
}

void App::sounds_window() {
    ImGui::SetNextWindowSize(ImVec2(560 * scale_, 520 * scale_), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Sounds", &show_sounds_, ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        return;
    }
    sound_list();
    if (sounds_.empty() && samples_.empty()) {
        ImGui::TextWrapped("The sound list knows Blood Bros.' sound program for now.");
        ImGui::End();
        return;
    }
    const bool can_play = audio_ != nullptr;
    ImGui::BeginDisabled(playing_code_ < 0 && playing_sample_ < 0);
    if (ImGui::Button("Stop")) stop_sound();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (playing_code_ >= 0) ImGui::Text("playing %02x", playing_code_);
    else if (playing_sample_ >= 0) ImGui::Text("playing sample %d", playing_sample_);
    else ImGui::TextDisabled("%s", can_play ? "nothing playing" : "no sound device");
    ImGui::SameLine();
    ImGui::Checkbox("Only those the game never asks for", &sounds_unused_only_);
    ImGui::SetNextItemWidth(120 * scale_);
    ImGui::SliderFloat("Music's length in a WAV (seconds)", &music_seconds_, 10.0f, 300.0f, "%.0f");
    item_tooltip("Music loops on: a WAV of it ends here. An effect's WAV ends once it has been quiet for a "
                          "second and a half.");

    int unused_count = 0;
    for (const SoundInfo &snd : sounds_) unused_count += unused(snd);
    ImGui::TextDisabled("%zu sounds in the sound program, %d of them never asked for by the game", sounds_.size(),
                        unused_count);
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    // Down to the samples' header; with the samples shown, six parts in ten.
    const float avail_h = ImGui::GetContentRegionAvail().y;
    const float list_h = std::max(160.0f * scale_, samples_open_ ? avail_h * 0.6f
                                                   : avail_h - (samples_.empty() ? 0 : ImGui::GetFrameHeightWithSpacing()));
    if (ImGui::BeginTable("sounds", 7, flags, ImVec2(0, list_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("Code");
        ImGui::TableSetupColumn("What");
        ImGui::TableSetupColumn("Channels");
        ImGui::TableSetupColumn("Priority");
        ImGui::TableSetupColumn("The game asks for it", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        size_t row = 0;
        for (const SoundInfo &snd : sounds_) {
            if (sounds_unused_only_ && !unused(snd)) continue;
            ImGui::PushID(snd.code);
            ImGui::TableNextRow();
            index_cell(row++);
            ImGui::TableNextColumn();
            ImGui::Text("%02x", snd.code);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(snd.kind == SoundInfo::Kind::Music ? "music"
                                   : snd.kind == SoundInfo::Kind::Fm  ? "effect (FM)"
                                                                       : "effect (samples)");
            ImGui::TableNextColumn();
            ImGui::Text("%d", snd.channels);
            ImGui::TableNextColumn();
            ImGui::Text("%02x", snd.priority);
            ImGui::TableNextColumn();
            if (snd.calls.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "never");
                item_tooltip("No call in the program asks for it: it's in the sound ROM but the game doesn't play it.");
            } else {
                ImGui::Text("from %zu place%s", snd.calls.size(), snd.calls.size() == 1 ? "" : "s");
                if (ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted("Calls in the program ROM:");
                    std::string list;
                    for (size_t i = 0; i < snd.calls.size(); ++i) {
                        char a[16];
                        std::snprintf(a, sizeof a, "%s%05x", i % 8 ? " " : (i ? "\n" : ""), snd.calls[i]);
                        list += a;
                    }
                    ImGui::TextUnformatted(list.c_str());
                    ImGui::EndTooltip();
                }
            }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!can_play);
            if (ImGui::SmallButton(playing_code_ == snd.code ? "Again" : "Play")) play_sound(snd.code);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("WAV out...")) {
                wav_code_ = snd.code;
                wav_sample_ = -1;
                char name[32];
                std::snprintf(name, sizeof name, "sound_%02x.wav", snd.code);
                ask_path(PathAction::ExportWav, "Write the sound as a WAV file (mono)", work_dir() / name);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    samples_open_ = !samples_.empty() && ImGui::CollapsingHeader("Samples (the OKI's ROM)");
    if (samples_open_) {
        if (ImGui::BeginTable("samples", 5, flags, ImVec2(0, std::max(120.0f * scale_, ImGui::GetContentRegionAvail().y)))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("#");
            ImGui::TableSetupColumn("Sample");
            ImGui::TableSetupColumn("Where in the ROM");
            ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("");
            ImGui::TableHeadersRow();
            for (size_t row = 0; row < samples_.size(); ++row) {
                const SampleInfo &smp = samples_[row];
                ImGui::PushID(1000 + smp.number);
                ImGui::TableNextRow();
                index_cell(row);
                ImGui::TableNextColumn();
                ImGui::Text("%d", smp.number);
                ImGui::TableNextColumn();
                ImGui::Text("%05x-%05x", smp.start, smp.end);
                ImGui::TableNextColumn();
                ImGui::Text("%u bytes", smp.end - smp.start + 1);
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(!can_play);
                if (ImGui::SmallButton("Play")) play_sample(smp.number);
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("WAV out...")) {
                    wav_sample_ = smp.number;
                    wav_code_ = -1;
                    char name[32];
                    std::snprintf(name, sizeof name, "sample_%02d.wav", smp.number);
                    ask_path(PathAction::ExportWav, "Write the sample as a WAV file (mono)", work_dir() / name);
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void App::ask_path(PathAction action, const std::string &title, fs::path suggestion) {
    path_action_ = action;
    path_title_ = title;
    std::snprintf(path_buf_, sizeof path_buf_, "%s", suggestion.string().c_str());
    open_path_popup_ = true;
}

fs::path App::zip_suggestion() const {
    const fs::path now(path_buf_);
    const fs::path dir = path_action_ == PathAction::SaveRomZip && now.has_parent_path() ? now.parent_path() : work_dir();
    return dir / (doc_.mod_file_stem(mod_name_buf_, mod_version_buf_) + ".zip");
}

bool App::is_source_rom(const fs::path &path) const {
    std::error_code ec;
    const auto same = [&](const fs::path &p) { return fs::exists(p, ec) && fs::equivalent(path, p, ec); };
    if (!fs::exists(path, ec)) return false;
    if (same(o_.roms)) return true;
    // A folder of sets: the set's zip, or its parent's.
    const romset::SetDef &set = *session_.set.def;
    if (same(o_.roms / (std::string(set.name) + ".zip"))) return true;
    return set.parent && same(o_.roms / (std::string(set.parent) + ".zip"));
}

// File > Mod name and version: what the patch and Save as ROM carry.
void App::mod_popup() {
    if (open_mod_popup_) {
        ImGui::OpenPopup("Mod");
        open_mod_popup_ = false;
    }
    if (!ImGui::BeginPopupModal("Mod", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) return;
    ImGui::TextUnformatted("The mod's name and version: the patch keeps them, and Save as ROM ends the zip's name with them.");
    ImGui::SetNextItemWidth(280 * scale_);
    bool enter = ImGui::InputText("Mod name", mod_name_buf_, sizeof mod_name_buf_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SetNextItemWidth(120 * scale_);
    enter |= ImGui::InputText("Version", mod_version_buf_, sizeof mod_version_buf_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::TextDisabled("Files: %s.zip, %s.tadpatch", doc_.mod_file_stem(mod_name_buf_, mod_version_buf_).c_str(),
                        doc_.mod_file_stem(mod_name_buf_, mod_version_buf_).c_str());
    if (ImGui::Button("OK") || enter) {
        doc_.set_mod(mod_name_buf_, mod_version_buf_);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void App::path_popup() {
    if (open_path_popup_) {
        ImGui::OpenPopup("###path");
        open_path_popup_ = false;
        no_chooser_ = false;
    }
    // Named by what it does.
    const char *caption = "File";
    switch (path_action_) {
    case PathAction::OpenRoms: caption = "Open ROM"; break;
    case PathAction::OpenPatch: caption = "Open patch"; break;
    case PathAction::SavePatch: caption = "Save patch"; break;
    case PathAction::SaveRomZip: caption = "Save as ROM"; break;
    case PathAction::ExportRoms: caption = "Export ROM files"; break;
    case PathAction::ExportPng:
    case PathAction::ExportSheet:
    case PathAction::ExportSprites: caption = "Save picture"; break;
    case PathAction::ImportPng:
    case PathAction::ImportSheet:
    case PathAction::ImportSprites: caption = "Load picture"; break;
    case PathAction::ExportGif: caption = "Save GIF"; break;
    case PathAction::ExportWav: caption = "Save WAV"; break;
    case PathAction::ExportPalette: caption = "Save palette"; break;
    case PathAction::ImportPalette: caption = "Load palette"; break;
    case PathAction::SaveTimeline: caption = "Save timeline"; break;
    case PathAction::LoadTimeline: caption = "Load timeline"; break;
    case PathAction::None: break;
    }
    ImGui::SetNextWindowSize(ImVec2(640 * scale_, 0));  // as tall as what it holds, each frame
    if (!ImGui::BeginPopupModal((std::string(caption) + "###path").c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    ImGui::TextUnformatted(path_title_.c_str());
    // The keys go to its first field as it opens.
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    // Save as ROM: the mod's name and version first; the zip's name ends
    // with them (unless it was changed by hand).
    bool ready = true;
    if (path_action_ == PathAction::SaveRomZip) {
        bool changed = false;
        ImGui::SetNextItemWidth(280 * scale_);
        changed |= ImGui::InputText("Mod name", mod_name_buf_, sizeof mod_name_buf_);
        ImGui::SetNextItemWidth(120 * scale_);
        changed |= ImGui::InputText("Version", mod_version_buf_, sizeof mod_version_buf_);
        const fs::path now(path_buf_);
        if (changed && now.filename().string() == zip_suggested_) {
            const fs::path next = now.parent_path() / zip_suggestion().filename();
            zip_suggested_ = next.filename().string();
            std::snprintf(path_buf_, sizeof path_buf_, "%s", next.string().c_str());
        }
        ready = mod_name_buf_[0] && mod_version_buf_[0];
        // A line either way, so the buttons stay where they are.
        ImGui::TextDisabled(ready ? "The zip's name and the patch carry the mod's name and version."
                                  : "Give the mod a name and a version: the zip's name and the patch carry them.");
        ImGui::TextUnformatted("Zip:");
    }
    ImGui::SetNextItemWidth(-1);
    const bool enter = ImGui::InputText("##path", path_buf_, sizeof path_buf_, ImGuiInputTextFlags_EnterReturnsTrue) && ready;
    if (ImGui::Button("Browse...")) {
        auto callback = [](void *self, const char *const *files, int) {
            App *app = static_cast<App *>(self);
            std::lock_guard lock(app->dialog_mutex_);
            if (!files) app->dialog_failed_ = true;  // no chooser on this system
            else if (files[0]) app->dialog_result_ = files[0];  // none: cancelled
        };
        const std::string where = path_buf_;
        if (path_action_ == PathAction::OpenRoms) {
            static const SDL_DialogFileFilter kSet[] = {{"ROM set (zip)", "zip"}};
            SDL_ShowOpenFileDialog(callback, this, window_, kSet, 1, where.c_str(), false);
        } else if (path_action_ == PathAction::ExportRoms) {
            SDL_ShowOpenFolderDialog(callback, this, window_, where.c_str(), false);
        } else {
            static const SDL_DialogFileFilter kPatch[] = {{"TAD reComp patch", "tadpatch"}};
            static const SDL_DialogFileFilter kPng[] = {{"PNG picture", "png"}};
            static const SDL_DialogFileFilter kTimeline[] = {{"TAD reComp timeline", "tadtimeline"}};
            static const SDL_DialogFileFilter kZip[] = {{"Zip archive", "zip"}};
            static const SDL_DialogFileFilter kPalette[] = {{"PNG picture or GIMP palette", "png;gpl"}};
            static const SDL_DialogFileFilter kWav[] = {{"WAV sound", "wav"}};
            static const SDL_DialogFileFilter kGif[] = {{"GIF animation", "gif"}};
            const PathAction a = path_action_;
            const SDL_DialogFileFilter *filters = a == PathAction::SavePatch || a == PathAction::OpenPatch       ? kPatch
                                                  : a == PathAction::SaveRomZip                                 ? kZip
                                                  : a == PathAction::SaveTimeline || a == PathAction::LoadTimeline ? kTimeline
                                                  : a == PathAction::ExportPalette || a == PathAction::ImportPalette ? kPalette
                                                  : a == PathAction::ExportWav                                  ? kWav
                                                  : a == PathAction::ExportGif                                  ? kGif
                                                                                                                   : kPng;
            if (a == PathAction::ImportPng || a == PathAction::ImportSheet || a == PathAction::ImportSprites ||
                a == PathAction::ImportPalette || a == PathAction::LoadTimeline || a == PathAction::OpenPatch)
                SDL_ShowOpenFileDialog(callback, this, window_, filters, 1, where.c_str(), false);
            else
                SDL_ShowSaveFileDialog(callback, this, window_, filters, 1, where.c_str());
        }
    }
    if (path_action_ == PathAction::OpenRoms) {
        ImGui::SameLine();
        if (ImGui::Button("Folder...")) {
            auto callback = [](void *self, const char *const *files, int) {
                App *app = static_cast<App *>(self);
                std::lock_guard lock(app->dialog_mutex_);
                if (!files) app->dialog_failed_ = true;
                else if (files[0]) app->dialog_result_ = files[0];
            };
            SDL_ShowOpenFolderDialog(callback, this, window_, path_buf_, false);
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!ready);
    const bool ok = ImGui::Button("OK");
    ImGui::EndDisabled();
    if (ok || enter) {
        const PathAction action = path_action_;
        path_action_ = PathAction::None;
        ImGui::CloseCurrentPopup();
        do_path(action, fs::path(path_buf_));
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        path_action_ = PathAction::None;
        ImGui::CloseCurrentPopup();
    }
    if (no_chooser_) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "This system opened no file chooser: type the path.");
    ImGui::EndPopup();
}

void App::do_path(PathAction action, const fs::path &path) {
    std::string error;
    switch (action) {
    case PathAction::OpenRoms:
        // Edits not saved: ask first.
        if (doc_.modified()) {
            pending_open_ = path;
            ask_quit_ = true;
        } else {
            open_next_ = path;
        }
        break;
    case PathAction::OpenPatch:
        // This set again, with the patch in place of the edits here.
        next_alone_ = false;
        next_patch_ = path;
        do_path(PathAction::OpenRoms, o_.roms);
        break;
    case PathAction::SavePatch:
        // A file that isn't the patch opened or saved here: asked first.
        if (std::error_code ec; fs::exists(path, ec) && !(fs::exists(patch_known_, ec) && fs::equivalent(path, patch_known_, ec))) {
            overwrite_ask_ = path;
            break;
        }
        if (doc_.save_patch(path, error)) {
            patch_path_ = path;
            patch_known_ = path;
            const romset::Patch p = doc_.patch();
            size_t bytes = 0;
            for (const auto &r : p.regions)
                for (const auto &run : r.runs) bytes += run.bytes.size();
            message("saved " + path.string() + " (" + std::to_string(bytes) + " bytes changed" +
                    (o_.patches.size() > 1 ? ", the edits of the " + std::to_string(o_.patches.size()) + " patches opened with them" : "") +
                    "); play it with --patch " + path.string());
        } else {
            message("not saved: " + error);
        }
        break;
    case PathAction::ExportRoms:
        if (doc_.export_rom_files(path, error)) message("ROM files written to " + path.string());
        else message("not written: " + error);
        break;
    case PathAction::SaveRomZip:
        doc_.set_mod(mod_name_buf_, mod_version_buf_);
        if (is_source_rom(path)) message("not written: the game's ROMs were loaded from " + path.string());
        else if (doc_.save_rom_zip(path, error)) message("written " + path.string() + "; play it with --roms " + path.string());
        else message("not written: " + error);
        break;
    case PathAction::ExportPng:
        if (!block_.tiles.empty()) write_picture(path, block_picture(doc_, block_, pens()));
        break;
    case PathAction::ImportPng: {
        Picture picture;
        PutResult r;
        if (block_.tiles.empty() || !read_picture(path, picture)) break;
        if (put_block_picture(doc_, block_, picture, pens(), r, error)) report_put(path, r);
        else message("not read: " + error);
        break;
    }
    case PathAction::ExportSheet: {
        write_picture(path, sheet_picture(doc_, bank_, sheet_from(), sheet_tiles(), columns_, colour_, pens(), sheet_cells()));
        break;
    }
    case PathAction::ImportSheet: {
        const GfxBank &bank = doc_.banks()[static_cast<size_t>(bank_)];
        Picture picture;
        PutResult r;
        if (!read_picture(path, picture)) break;
        if (put_sheet_picture(doc_, bank_, sheet_from(), sheet_tiles(), columns_, colour_, picture, pens(), r, error,
                              sheet_cells()))
            report_put(path, r);
        else
            message("not read: " + error + " (" + bank.name + ", " + std::to_string(columns_) + " cells of " +
                    std::to_string(block_w_) + " x " + std::to_string(block_h_) + " a row)");
        break;
    }
    case PathAction::ExportSprites: {
        const SpritesPicture p =
            sprites_picture(doc_, picture_sprites_, picture_palette_.empty() ? pens() : palette_pens(picture_palette_));
        if (p.picture.px.empty()) message("nothing to write");
        else write_picture(path, p.picture);
        break;
    }
    case PathAction::ExportGif: {
        const std::vector<PlayFrame> frames =
            play_frames(doc_, picture_play_, picture_palette_.empty() ? pens() : palette_pens(picture_palette_));
        std::vector<frontend::GifFrame> gif;
        for (const PlayFrame &f : frames) gif.push_back({f.picture.px, f.delay});
        if (frames.empty()) message("nothing to write");
        else if (frontend::write_gif(path, frames.front().picture.w, frames.front().picture.h, gif))
            message("GIF: " + path.string() + " (" + std::to_string(frames.size()) + " pictures)");
        else message("not written: " + path.string());
        break;
    }
    case PathAction::ExportWav: {
        int rate = 0;
        std::vector<s16> audio;
        if (wav_sample_ >= 0) {
            audio = doc_.inspect().sample_audio(wav_sample_, rate);
        } else {
            for (const SoundInfo &snd : sounds_)
                if (snd.code == wav_code_) audio = sound_audio(doc_.inspect(), snd, music_seconds_, rate);
        }
        if (audio.empty()) message("nothing to write: it stays silent");
        else if (frontend::write_wav(path, rate, audio))
            message("WAV: " + path.string() + " (" + std::to_string(audio.size() / static_cast<size_t>(rate)) + " s)");
        else message("not written: " + path.string());
        break;
    }
    case PathAction::ImportSprites: {
        Picture picture;
        PutResult r;
        if (!read_picture(path, picture)) break;
        if (put_sprites_picture(doc_, picture_sprites_, picture,
                                picture_palette_.empty() ? pens() : palette_pens(picture_palette_), r, error))
            report_put(path, r);
        else message("not read: " + error);
        break;
    }
    case PathAction::ExportPalette: {
        const std::vector<u32> pal = doc_.inspect().palette();
        if (path.extension() == ".gpl") {
            std::ofstream out(path, std::ios::binary);
            out << palette_gpl(pal, std::string(session_.set.def->name) + " palette");
            message(out ? "written " + path.string() : "couldn't write " + path.string());
        } else {
            write_picture(path, palette_picture(pal, 8));
        }
        break;
    }
    case PathAction::ImportPalette: {
        std::vector<u32> colours;
        if (path.extension() == ".gpl") {
            std::ifstream in(path, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!in && text.empty()) {
                message("couldn't read " + path.string());
                break;
            }
            if (!palette_from_gpl(text, colours, error)) {
                message("not read: " + error);
                break;
            }
        } else {
            Picture picture;
            if (!read_picture(path, picture)) break;
            if (!palette_from_picture(picture, doc_.inspect().palette().size(), colours, error)) {
                message("not read: " + error);
                break;
            }
        }
        PaletteResult r;
        if (!put_palette(doc_, colours, r, error)) {
            message("not read: " + error);
            break;
        }
        std::string text = "read " + path.string() + ": ";
        if (!r.pens) {
            text += "no colour changed";
        } else {
            text += std::to_string(r.pens) + " pens changed, " + std::to_string(r.written) + " of them written in " +
                    std::to_string(r.places) + (r.places == 1 ? " place" : " places") + " of the ROMs";
            if (!r.missed.empty()) {
                text += "; " + std::to_string(r.missed.size()) + " not found there as they are now (in a fade? pause where the scene shows): pen";
                for (size_t i = 0; i < r.missed.size() && i < 8; ++i) text += " " + std::to_string(r.missed[i]);
                if (r.missed.size() > 8) text += "...";
            }
        }
        message(text);
        break;
    }
    case PathAction::SaveTimeline:
        if (timeline_.save(path, error)) {
            timeline_path_ = path;
            message("saved " + path.string() + " (" + std::to_string(timeline_.length()) + " frames)");
        } else {
            message("not saved: " + error);
        }
        break;
    case PathAction::LoadTimeline:
        if (load_timeline(path, timeline_.current())) message("loaded " + path.string() + " (" + std::to_string(timeline_.length()) + " frames)");
        else message("not loaded: " + path.string());
        break;
    case PathAction::None: break;
    }
}

}  // namespace

int main(int argc, char **argv) {
    frontend::use_parent_console();
    // The editor's own options; the rest are the programs' (--roms, --game,
    // --patch, --saves...).
    int frames = 0;
    fs::path screenshot;
    std::string open;
    fs::path timeline;
    int at = 1;
    bool self_test = false;
    int scenes_tab = -1;
    u32 pick_step = 0;
    fs::path script;
    bool no_patch = false;  // the ROMs alone: the set's saved patch isn't opened with it
    std::vector<char *> args{argv[0]};
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--ui-frames" && i + 1 < argc) frames = std::max(1, std::atoi(argv[++i]));
        else if (a == "--ui-screenshot" && i + 1 < argc) screenshot = argv[++i];
        else if (a == "--open" && i + 1 < argc) open = argv[++i];
        else if (a == "--timeline" && i + 1 < argc) timeline = argv[++i];
        else if (a == "--at" && i + 1 < argc) at = std::atoi(argv[++i]);
        else if (a == "--ui-test") self_test = true;
        else if (a == "--ui-scenes-tab" && i + 1 < argc) scenes_tab = std::atoi(argv[++i]);
        else if (a == "--ui-pick-step" && i + 1 < argc) pick_step = static_cast<u32>(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--ui-script" && i + 1 < argc) script = argv[++i];
        else if (a == "--no-patch") no_patch = true;
        else args.push_back(argv[i]);
    }
    Options o;
    std::string error;
    if (!parse_options(static_cast<int>(args.size()), args.data(), false, "", o, error)) {
        std::fprintf(stderr, "%s\n%s", error.c_str(), usage(argv[0], false).c_str());
        return 2;
    }
    if (o.help) {
        std::printf("tadedit: plays a game and edits its graphics while it runs.\n%s"
                    "  --open B:CODE[:WxH[c]] open tiles from the start: bank number, code in hex;\n"
                    "                       c: the block's tiles go down columns\n"
                    "  --no-patch           the ROMs alone: the set's saved patch (<set>.tadpatch) isn't opened with it\n"
                    "  --timeline FILE      load a timeline (.tadtimeline) and stop at its start\n"
                    "  --at N               ... or at frame N of it\n"
                    "  --ui-frames N        run N frames and quit (tests)\n"
                    "  --ui-screenshot FILE then write the window as PNG\n"
                    "  --ui-scenes-tab N    open the Scenes window's tab N (1 Enemies, 2 Objects)\n"
                    "  --ui-pick-step HEX   pick the spawn step at HEX for the Enemy window\n"
                    "  --ui-script FILE     drive the UI from FILE (see docs/editor.md), then quit\n",
                    usage(argv[0], false).c_str());
        return 0;
    }
    if (o.version) {
        std::printf("tadedit %s\n", TADRECOMP_VERSION);
        return 0;
    }
    if (o.list) {
        for (const romset::SetDef *s : all_sets()) std::printf("%-10s %s\n", s->name, s->title);
        return 0;
    }
    // The window first: with no set given, or one that doesn't open, it
    // opens empty, to open one from there.
    Shell shell;
    if (!shell.init(o, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    // Opens the set `opts` names for editing; `why` says why not. With no
    // patch given, the set's own (what Save patch wrote for it before, in
    // --saves or beside the ROMs) is opened with it and goes into `opts`, so
    // the edits go on from where they were saved; `note` says so. Not with
    // `own_patch` false (--no-patch, File > Open without its patch).
    auto open_set = [](Options &opts, std::unique_ptr<Session> &out, std::string &why, std::string &note, bool own_patch = true) {
        auto s = std::make_unique<Session>();
        if (!open_session(opts, *s, why, true)) return false;
        if (!s->game->inspect()) {
            why = std::string("the editor doesn't support ") + s->set.def->title + " yet";
            return false;
        }
        std::error_code ec;
        if (const fs::path own = work_dir_of(opts) / (std::string(s->set.def->name) + ".tadpatch");
            own_patch && opts.patches.empty() && fs::is_regular_file(own, ec)) {
            Options with = opts;
            with.patches = {own};
            auto patched = std::make_unique<Session>();
            std::string not_applied;
            if (open_session(with, *patched, not_applied, true) && patched->game->inspect()) {
                s = std::move(patched);
                opts = with;
                note = "opened with " + own.string() + ", the patch saved for this set (File > Open patch: another)";
            } else {
                note = "the ROMs alone: " + not_applied;
            }
        }
        out = std::move(s);
        return true;
    };
    std::unique_ptr<Session> session;
    std::string why, note;
    if (!o.roms.empty() && !open_set(o, session, why, note, !no_patch)) std::fprintf(stderr, "%s\n", why.c_str());
    // A script drives an open set: with none, it would wait at the empty
    // window for good.
    if (!script.empty() && !session) {
        std::fprintf(stderr, "--ui-script %s: no set is open for it (give --roms; the empty window alone: --ui-frames N --ui-screenshot FILE)\n",
                     script.c_str());
        return 2;
    }
    bool first = true;  // the command line's --open, --timeline... are for the first set
    for (;;) {
        // Another set: as given on the command line, less its set and patches.
        auto next_options = [&](const fs::path &roms) {
            Options n = o;
            n.roms = roms;
            n.game.clear();
            n.patches.clear();
            return n;
        };
        if (!session) {
            const std::optional<fs::path> next = shell.run_empty(why, frames, screenshot);
            if (!next) return 0;
            Options n = next_options(*next);
            if (open_set(n, session, why, note)) {
                o = n;
                why.clear();
            }
            continue;
        }
        std::unique_ptr<Session> next_session;
        Options next_o;
        {
            App app(o, *session, shell);
            if (!app.init(error)) {
                std::fprintf(stderr, "%s\n", error.c_str());
                return 1;
            }
            if (!note.empty()) app.say(std::exchange(note, {}));
            if (first) {
                first = false;
                if (!open.empty() && !app.open_at_start(open)) std::fprintf(stderr, "--open %s: no such tiles\n", open.c_str());
                if (!timeline.empty() && !app.load_timeline(timeline, at)) return 1;
                if (self_test) app.self_test();
                if (scenes_tab >= 0) app.open_scenes_tab(scenes_tab);
                if (pick_step) app.pick_step(pick_step);
                if (!script.empty() && !app.load_script(script, error)) {
                    std::fprintf(stderr, "%s\n", error.c_str());
                    return 1;
                }
            }
            // Until the window closes, or another set opens (this one stays
            // if it doesn't).
            for (;;) {
                const std::optional<fs::path> next = app.run(frames, screenshot);
                if (!next) return 0;
                next_o = next_options(*next);
                // File > Open patch: this set again, with that patch.
                if (const std::optional<fs::path> patch = app.take_next_patch()) next_o.patches = {*patch};
                const bool alone = app.take_next_alone();
                std::string not_opened;
                if (open_set(next_o, next_session, not_opened, note, !alone)) break;
                app.say("not opened: " + not_opened);
            }
        }
        session = std::move(next_session);
        o = next_o;
    }
}
