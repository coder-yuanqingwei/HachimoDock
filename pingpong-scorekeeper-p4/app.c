#define HACHI_NATIVE_CANVAS 1
#include "hachi.h"
#include "art_data.h"

enum {
    VIEW_SETUP,
    VIEW_PLAYING,
    VIEW_CONFIRM,
    VIEW_PAUSE_PICK,
    VIEW_PAUSED,
    VIEW_OVER,
    VIEW_HISTORY
};

enum { SIDE_A = 0, SIDE_B = 1, SIDE_NONE = 2 };
enum { ACT_NONE, ACT_UNDO, ACT_PAUSE, ACT_SERVE, ACT_SIDES, ACT_HISTORY, ACT_RESET,
       ACT_CONFIRM, ACT_AGAIN, ACT_SETUP, ACT_CLOSE };

enum { COLOR_BG = 0x0b1220, COLOR_SURFACE = 0x131e2e, COLOR_ELEVATED = 0x1b2a40,
       COLOR_BORDER = 0x2a3b53, COLOR_TEXT = 0xf4f7fb, COLOR_MUTED = 0x91a2b8,
       COLOR_BLUE = 0x4da3ff, COLOR_RED = 0xff5d6c, COLOR_GREEN = 0x39d98a,
       COLOR_AMBER = 0xffc857 };

typedef struct { int a, b, winner; } GameRecord;
typedef struct { int valid, view, score_a, score_b, server, pending; } UndoState;

static const int target_values[] = {11, 15, 21};
static const int best_values[] = {1, 3, 5};
static const uint8_t *const blue_digits[] = {
    art_blue_0, art_blue_1, art_blue_2, art_blue_3, art_blue_4,
    art_blue_5, art_blue_6, art_blue_7, art_blue_8, art_blue_9
};
static const unsigned blue_digit_sizes[] = {
    art_blue_0_len, art_blue_1_len, art_blue_2_len, art_blue_3_len, art_blue_4_len,
    art_blue_5_len, art_blue_6_len, art_blue_7_len, art_blue_8_len, art_blue_9_len
};
static const uint8_t *const red_digits[] = {
    art_red_0, art_red_1, art_red_2, art_red_3, art_red_4,
    art_red_5, art_red_6, art_red_7, art_red_8, art_red_9
};
static const unsigned red_digit_sizes[] = {
    art_red_0_len, art_red_1_len, art_red_2_len, art_red_3_len, art_red_4_len,
    art_red_5_len, art_red_6_len, art_red_7_len, art_red_8_len, art_red_9_len
};
static int target_index = 0;
static int best_index = 1;
static int serve_interval = 2;
static int score_a, score_b;
static int games_a, games_b;
static int view = VIEW_SETUP;
static int pending_winner = SIDE_NONE;
static int start_server = SIDE_A;
static int server = SIDE_A;
static int pause_used;
static int pause_side = SIDE_NONE;
static int pause_left_ms;
static int swapped;
static int history_return = VIEW_PLAYING;
static int history_overflow;
static GameRecord history[5];
static UndoState undo_state;
static char message[96];
static unsigned now_ms;
static int clock_primed;
static unsigned message_started_ms;
static int reset_armed;
static unsigned reset_started_ms;
static int touch_active, touch_valid, touch_x, touch_y;
static unsigned touch_started_ms;

#define ART(name, x, y, w, h) hachi_sprite((x), (y), (w), (h), art_##name, art_##name##_len)

static unsigned str_len(const char *text) {
    unsigned length = 0;
    while (text[length]) ++length;
    return length;
}

static void str_copy(char *destination, unsigned capacity, const char *source) {
    unsigned index = 0;
    if (!capacity) return;
    while (index + 1 < capacity && source[index]) {
        destination[index] = source[index];
        ++index;
    }
    destination[index] = 0;
}

static void append_uint(char *destination, unsigned capacity, unsigned *position, unsigned value) {
    char digits[12];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value && count < sizeof(digits));
    while (count && *position + 1 < capacity) {
        destination[(*position)++] = digits[--count];
    }
    destination[*position] = 0;
}

static void append_text(char *destination, unsigned capacity, unsigned *position, const char *text) {
    while (*text && *position + 1 < capacity) destination[(*position)++] = *text++;
    destination[*position] = 0;
}

static int abs_i(int value) { return value < 0 ? -value : value; }
static int other_side(int side) { return side == SIDE_A ? SIDE_B : SIDE_A; }
static int current_target(void) { return target_values[target_index]; }
static int current_best(void) { return best_values[best_index]; }
static int wins_needed(void) { return (current_best() + 1) / 2; }
static int completed_games(void) { return games_a + games_b; }

static int is_game_won(int a, int b) {
    return a >= current_target() && a - b >= 2;
}

static int server_at(int a, int b, int initial) {
    int total = a + b;
    int deuce = a >= current_target() - 1 && b >= current_target() - 1;
    if (deuce) return total % 2 == 0 ? initial : other_side(initial);
    return (total / serve_interval) % 2 == 0 ? initial : other_side(initial);
}

static int next_callout(int side) {
    int a = side == SIDE_A ? score_a + 1 : score_a;
    int b = side == SIDE_A ? score_b : score_b + 1;
    if (!is_game_won(a, b)) return 0;
    return (side == SIDE_A ? games_a : games_b) + 1 >= wins_needed() ? 2 : 1;
}

static void notify(const char *text) {
    str_copy(message, sizeof(message), text);
    message_started_ms = now_ms;
}

static int message_visible(void) {
    return message[0] && (unsigned)(now_ms - message_started_ms) < 2200u;
}

static void cancel_touch(void) {
    touch_active = 0;
    touch_valid = 0;
}

static void snapshot_undo(void) {
    undo_state.valid = 1;
    undo_state.view = VIEW_PLAYING;
    undo_state.score_a = score_a;
    undo_state.score_b = score_b;
    undo_state.server = server;
    undo_state.pending = SIDE_NONE;
}

static void clear_undo(void) { undo_state.valid = 0; }

static uint32_t history_word(const GameRecord *record) {
    if (record->a < 0 || record->b < 0 || record->a > 32767 || record->b > 32767) return 0;
    return (uint32_t)record->a | ((uint32_t)record->b << 15) | ((uint32_t)record->winner << 30);
}

static uint32_t state_hash(const uint32_t words[7]) {
    uint32_t hash = 2166136261u;
    for (int index = 0; index < 7; ++index) hash = (hash ^ words[index]) * 16777619u;
    return hash;
}

static void save_state(void) {
    uint32_t words[7];
    int count = completed_games();
    int first = count > 4 ? 1 : 0;
    int overflow = count > 4;
    words[0] = (uint32_t)score_a;
    words[1] = (uint32_t)score_b;
    for (int index = 0; index < 4; ++index) {
        int record_index = first + index;
        words[3 + index] = record_index < count ? history_word(&history[record_index]) : 0;
        if (record_index < count && !words[3 + index]) overflow = 1;
    }
    uint32_t meta = (uint32_t)target_index | ((uint32_t)best_index << 2) |
        ((uint32_t)(serve_interval == 2) << 4) | ((uint32_t)games_a << 5) |
        ((uint32_t)games_b << 7) | ((uint32_t)(view == VIEW_HISTORY ? history_return : view) << 9) |
        ((uint32_t)pending_winner << 12) | ((uint32_t)pause_used << 14) |
        ((uint32_t)pause_side << 16) | ((uint32_t)((pause_left_ms + 999) / 1000) << 18) |
        ((uint32_t)start_server << 24) | ((uint32_t)server << 25) |
        ((uint32_t)swapped << 26) | ((uint32_t)history_return << 27) |
        (overflow ? (1u << 30) : 0u) | 0x80000000u;
    words[2] = meta;
    for (int slot = 0; slot < 7; ++slot) hachi_save(slot, (int)words[slot]);
    uint32_t signature = (0x5050u << 16) | (state_hash(words) & 0xffffu);
    hachi_save(7, (int)signature);
}

static int restore_state(void) {
    uint32_t signature = (uint32_t)hachi_load(7, 0);
    if ((signature >> 16) != 0x5050u) return 0;
    uint32_t words[7];
    for (int slot = 0; slot < 7; ++slot) words[slot] = (uint32_t)hachi_load(slot, 0);
    if ((state_hash(words) & 0xffffu) != (signature & 0xffffu)) return 0;
    uint32_t meta = words[2];
    if (!(meta & 0x80000000u)) return 0;

    int restored_target = (int)(meta & 3u);
    int restored_best = (int)((meta >> 2) & 3u);
    int restored_interval = (meta & (1u << 4)) ? 2 : 1;
    int restored_games_a = (int)((meta >> 5) & 3u);
    int restored_games_b = (int)((meta >> 7) & 3u);
    int restored_view = (int)((meta >> 9) & 7u);
    int restored_pending = (int)((meta >> 12) & 3u);
    int restored_pause_used = (int)((meta >> 14) & 3u);
    int restored_pause_side = (int)((meta >> 16) & 3u);
    int restored_seconds = (int)((meta >> 18) & 63u);
    int restored_start = (int)((meta >> 24) & 1u);
    int restored_server = (int)((meta >> 25) & 1u);
    int restored_swapped = (int)((meta >> 26) & 1u);
    int restored_history_return = (int)((meta >> 27) & 7u);
    int restored_overflow = (int)((meta >> 30) & 1u);
    int restored_score_a = (int)words[0];
    int restored_score_b = (int)words[1];

    if (restored_target > 2 || restored_best > 2 || restored_games_a > 3 || restored_games_b > 3 ||
        restored_view > VIEW_OVER || restored_pending > SIDE_NONE || restored_pause_used > 3 ||
        restored_pause_side > SIDE_NONE || restored_seconds > 60 || restored_start > 1 ||
        restored_server > 1 || restored_swapped > 1 || restored_history_return > VIEW_OVER ||
        restored_score_a < 0 || restored_score_b < 0) return 0;

    target_index = restored_target;
    best_index = restored_best;
    serve_interval = restored_interval;
    games_a = restored_games_a;
    games_b = restored_games_b;
    view = restored_view;
    pending_winner = restored_pending;
    pause_used = restored_pause_used;
    pause_side = restored_pause_side;
    pause_left_ms = restored_seconds * 1000;
    start_server = restored_start;
    server = restored_server;
    swapped = restored_swapped;
    history_return = restored_history_return;
    history_overflow = restored_overflow;
    score_a = restored_score_a;
    score_b = restored_score_b;

    int count = completed_games();
    if (count > 5 || (count > 4 && !history_overflow)) return 0;
    if (view == VIEW_SETUP && (count || score_a || score_b)) return 0;
    if (view == VIEW_CONFIRM && (pending_winner == SIDE_NONE ||
        !is_game_won(pending_winner == SIDE_A ? score_a : score_b,
                     pending_winner == SIDE_A ? score_b : score_a))) return 0;
    if (view == VIEW_OVER && games_a < wins_needed() && games_b < wins_needed()) return 0;
    if (view == VIEW_PAUSED && (pause_side == SIDE_NONE || !(pause_used & (1 << pause_side)))) return 0;
    if (view == VIEW_PAUSE_PICK && (pause_side != SIDE_NONE || pause_used == 3)) return 0;

    for (int index = 0; index < 5; ++index) history[index] = (GameRecord){0, 0, 0};
    int first = count > 4 ? 1 : 0;
    for (int slot = 0; slot < 4; ++slot) {
        int record_index = first + slot;
        if (record_index >= count) continue;
        uint32_t packed = words[3 + slot];
        if (!packed) {
            if (!history_overflow) return 0;
            continue;
        }
        GameRecord record;
        record.a = (int)(packed & 0x7fffu);
        record.b = (int)((packed >> 15) & 0x7fffu);
        record.winner = (int)((packed >> 30) & 1u);
        if (record.winner > 1 || !is_game_won(record.winner == SIDE_A ? record.a : record.b,
                                              record.winner == SIDE_A ? record.b : record.a)) return 0;
        history[record_index] = record;
    }
    return 1;
}

static void reset_match_state(void) {
    score_a = 0;
    score_b = 0;
    games_a = 0;
    games_b = 0;
    pending_winner = SIDE_NONE;
    start_server = SIDE_A;
    server = SIDE_A;
    pause_used = 0;
    pause_side = SIDE_NONE;
    pause_left_ms = 0;
    swapped = 0;
    history_overflow = 0;
    history_return = VIEW_PLAYING;
    for (int index = 0; index < 5; ++index) history[index] = (GameRecord){0, 0, 0};
    clear_undo();
    cancel_touch();
    reset_armed = 0;
}

static void start_match(void) {
    reset_match_state();
    view = VIEW_PLAYING;
    save_state();
    notify("比赛开始");
}

static void return_to_setup(void) {
    reset_match_state();
    view = VIEW_SETUP;
    save_state();
}

static void confirm_game(void) {
    if (view != VIEW_CONFIRM || pending_winner == SIDE_NONE) return;
    int winner = pending_winner;
    int count = completed_games();
    if (count < 5) history[count] = (GameRecord){score_a, score_b, winner};
    if (winner == SIDE_A) ++games_a; else ++games_b;
    pending_winner = SIDE_NONE;
    clear_undo();
    if ((winner == SIDE_A ? games_a : games_b) >= wins_needed()) {
        view = VIEW_OVER;
        save_state();
        notify("比赛结束");
        return;
    }
    score_a = 0;
    score_b = 0;
    start_server = completed_games() % 2;
    server = start_server;
    view = VIEW_PLAYING;
    save_state();
    notify("进入下一局");
}

static void add_point(int side) {
    if (view == VIEW_PAUSED || view == VIEW_PAUSE_PICK) {
        notify("比赛暂停中");
        return;
    }
    if (view == VIEW_OVER) {
        notify("比赛已结束");
        return;
    }
    if (view == VIEW_CONFIRM) {
        if (side == pending_winner) confirm_game();
        else notify("请由赢家确认本局");
        return;
    }
    if (view != VIEW_PLAYING) return;
    snapshot_undo();
    if (side == SIDE_A) ++score_a; else ++score_b;
    server = server_at(score_a, score_b, start_server);
    if (is_game_won(score_a, score_b)) {
        pending_winner = side;
        view = VIEW_CONFIRM;
    }
    save_state();
}

static void minus_point(int side) {
    if (view != VIEW_PLAYING) {
        notify("当前阶段不能减分");
        return;
    }
    int current = side == SIDE_A ? score_a : score_b;
    if (current <= 0) {
        notify("比分已经为 0");
        return;
    }
    snapshot_undo();
    if (side == SIDE_A) --score_a; else --score_b;
    server = server_at(score_a, score_b, start_server);
    save_state();
}

static void undo_point(void) {
    if (view == VIEW_PAUSED || view == VIEW_PAUSE_PICK) {
        notify("比赛暂停中");
        return;
    }
    if (!undo_state.valid || (view != VIEW_PLAYING && view != VIEW_CONFIRM)) {
        notify("没有可撤销的操作");
        return;
    }
    score_a = undo_state.score_a;
    score_b = undo_state.score_b;
    server = undo_state.server;
    pending_winner = undo_state.pending;
    view = undo_state.view;
    undo_state.valid = 0;
    save_state();
    notify("已撤销上一分");
}

static void begin_pause(int side) {
    if (pause_used & (1 << side)) {
        notify("该方本场暂停已用完");
        return;
    }
    pause_used |= 1 << side;
    pause_side = side;
    pause_left_ms = 60000;
    view = VIEW_PAUSED;
    cancel_touch();
    save_state();
    notify("暂停开始");
}

static void resume_pause(int automatic) {
    if (view != VIEW_PAUSED || pause_side == SIDE_NONE) return;
    pause_side = SIDE_NONE;
    pause_left_ms = 0;
    view = VIEW_PLAYING;
    save_state();
    notify(automatic ? "暂停结束，比赛继续" : "比赛继续");
}

static void toggle_pause(void) {
    if (view == VIEW_PAUSED) {
        if (pause_side == SIDE_NONE) notify("请选择暂停方");
        else resume_pause(0);
        return;
    }
    if (view == VIEW_PAUSE_PICK) {
        notify("请选择暂停方");
        return;
    }
    if (view != VIEW_PLAYING) {
        notify("当前阶段不能暂停");
        return;
    }
    int available_a = !(pause_used & 1);
    int available_b = !(pause_used & 2);
    if (!available_a && !available_b) {
        notify("双方暂停次数均已用完");
        return;
    }
    if (available_a && available_b) {
        pause_side = SIDE_NONE;
        view = VIEW_PAUSE_PICK;
        save_state();
    } else {
        begin_pause(available_a ? SIDE_A : SIDE_B);
    }
}

static void choose_pause(int side) {
    if (view != VIEW_PAUSE_PICK) return;
    if (pause_used & (1 << side)) notify("该方本场暂停已用完");
    else begin_pause(side);
}

static void swap_serve(void) {
    if (view != VIEW_PLAYING) {
        notify("当前阶段不能换发");
        return;
    }
    server = other_side(server);
    int natural = server_at(score_a, score_b, SIDE_A);
    start_server = natural == server ? SIDE_A : SIDE_B;
    save_state();
    notify("已手动换发");
}

static void swap_sides(void) {
    if (view != VIEW_PLAYING && view != VIEW_PAUSED) {
        notify("当前阶段不能换边");
        return;
    }
    swapped ^= 1;
    save_state();
    notify(swapped ? "已记录换边，A/B 计分键保持不变" : "已取消换边提示");
}

static void show_history(void) {
    if (view == VIEW_HISTORY) return;
    history_return = view;
    view = VIEW_HISTORY;
    cancel_touch();
}

static void close_history(void) {
    if (view != VIEW_HISTORY) return;
    view = history_return;
    cancel_touch();
}

static void reset_match(void) {
    if (reset_armed && (unsigned)(now_ms - reset_started_ms) < 3000u) {
        return_to_setup();
        notify("已重置比赛");
        return;
    }
    reset_armed = 1;
    reset_started_ms = now_ms;
    notify("再点一次“重置”确认");
}

static void perform_action(int action) {
    if (action == ACT_UNDO) undo_point();
    else if (action == ACT_PAUSE) toggle_pause();
    else if (action == ACT_SERVE) swap_serve();
    else if (action == ACT_SIDES) swap_sides();
    else if (action == ACT_HISTORY) show_history();
    else if (action == ACT_RESET) reset_match();
    else if (action == ACT_CONFIRM) confirm_game();
    else if (action == ACT_AGAIN) start_match();
    else if (action == ACT_SETUP) return_to_setup();
    else if (action == ACT_CLOSE) close_history();
}

static void handle_key(int key) {
    cancel_touch();
    if (view == VIEW_HISTORY) {
        close_history();
        return;
    }
    if (view == VIEW_SETUP) {
        if (key == HACHI_A || key == HACHI_B) start_match();
        else if (key == HACHI_LEFT || key == HACHI_RIGHT) {
            target_index = (target_index + (key == HACHI_LEFT ? 2 : 1)) % 3;
            save_state();
        } else if (key == HACHI_UP || key == HACHI_DOWN) {
            best_index = (best_index + (key == HACHI_UP ? 2 : 1)) % 3;
            save_state();
        }
        return;
    }
    if (view == VIEW_PLAYING) {
        if (key == HACHI_A) add_point(SIDE_A);
        else if (key == HACHI_B) add_point(SIDE_B);
        else if (key == HACHI_LEFT) minus_point(SIDE_A);
        else if (key == HACHI_RIGHT) minus_point(SIDE_B);
        else if (key == HACHI_UP) undo_point();
        else if (key == HACHI_DOWN) toggle_pause();
        return;
    }
    if (view == VIEW_CONFIRM) {
        if (key == HACHI_A) add_point(SIDE_A);
        else if (key == HACHI_B) add_point(SIDE_B);
        else if (key == HACHI_UP) undo_point();
        else if (key == HACHI_DOWN) notify("当前阶段不能暂停");
        else notify("局末请确认或撤销");
        return;
    }
    if (view == VIEW_PAUSE_PICK) {
        if (key == HACHI_A) choose_pause(SIDE_A);
        else if (key == HACHI_B) choose_pause(SIDE_B);
        else if (key == HACHI_DOWN) notify("请选择暂停方");
        else notify("请选择暂停方");
        return;
    }
    if (view == VIEW_PAUSED) {
        if (key == HACHI_DOWN || key == HACHI_A || key == HACHI_B) {
            if (pause_side == SIDE_NONE) notify("请选择暂停方");
            else resume_pause(0);
        } else notify("比赛暂停中");
        return;
    }
    if (view == VIEW_OVER) {
        if (key == HACHI_A) start_match();
        else if (key == HACHI_B) return_to_setup();
        else if (key == HACHI_UP) show_history();
        else notify("比赛已结束");
    }
}

static unsigned text_width(const char *text, int px) {
    unsigned width = 0;
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor) {
        unsigned codepoint = *cursor++;
        if (codepoint >= 0xc2 && codepoint <= 0xdf) {
            codepoint = ((codepoint & 0x1fu) << 6) | (*cursor++ & 0x3fu);
        } else if (codepoint >= 0xe0 && codepoint <= 0xef) {
            unsigned second = *cursor++;
            unsigned third = *cursor++;
            codepoint = ((codepoint & 0x0fu) << 12) | ((second & 0x3fu) << 6) | (third & 0x3fu);
        } else if (codepoint >= 0xf0 && codepoint <= 0xf4) {
            unsigned second = *cursor++;
            unsigned third = *cursor++;
            unsigned fourth = *cursor++;
            codepoint = ((codepoint & 7u) << 18) | ((second & 0x3fu) << 12) |
                ((third & 0x3fu) << 6) | (fourth & 0x3fu);
        }
        width += codepoint < 128 ? (unsigned)((px * 3 + 4) / 10) : (unsigned)px;
    }
    return width;
}

static void draw_text(int x, int y, int px, int color, const char *text) {
    hachi_text(x, y, px, color, text, str_len(text));
}

static void draw_text_center(int center_x, int y, int px, int color, const char *text) {
    draw_text(center_x - (int)(text_width(text, px) / 2), y, px, color, text);
}

static void draw_text_in_box(int x, int y, int width, int height, int px, int color, const char *text) {
    draw_text(x + (width - (int)text_width(text, px)) / 2,
              y + (height - px) / 2, px, color, text);
}

static void draw_text_right(int right_x, int y, int px, int color, const char *text) {
    draw_text(right_x - (int)text_width(text, px), y, px, color, text);
}

static void draw_button(int x, int y, int width, int height, const char *label,
                        int enabled, int primary) {
    int fill = primary ? COLOR_GREEN : COLOR_ELEVATED;
    int color = primary ? COLOR_BG : COLOR_TEXT;
    if (!enabled) {
        fill = COLOR_SURFACE;
        color = COLOR_MUTED;
    }
    hachi_rect(x, y, width, height, fill);
    hachi_rect(x, y, width, 2, primary && enabled ? COLOR_TEXT : COLOR_BORDER);
    draw_text_in_box(x, y, width, height, 16, color, label);
}

static void draw_pill(int center_x, int y, int width, int height, int color, int text_color,
                      const char *label) {
    hachi_rect(center_x - width / 2, y, width, height, color);
    draw_text_in_box(center_x - width / 2, y, width, height, 14, text_color, label);
}

static void draw_digit(const uint8_t *data, unsigned size, int x, int y) {
    hachi_sprite(x, y, 58, 96, data, size);
}

static void draw_score(int value, int side, int center_x, int y) {
    char digits[12];
    unsigned position = 0;
    append_uint(digits, sizeof(digits), &position, (unsigned)value);
    int count = (int)position;
    if (count > 5) {
        draw_text_center(center_x, y + 20, 48, side == SIDE_A ? COLOR_BLUE : COLOR_RED, digits);
        return;
    }
    const uint8_t *const *assets = side == SIDE_A ? blue_digits : red_digits;
    const unsigned *sizes = side == SIDE_A ? blue_digit_sizes : red_digit_sizes;
    int start_x = center_x - count * 29;
    for (int index = 0; index < count; ++index)
        draw_digit(assets[digits[index] - '0'], sizes[digits[index] - '0'], start_x + index * 58, y);
}

static void draw_topbar(void) {
    hachi_rect(0, 0, 640, 60, COLOR_SURFACE);
    hachi_rect(0, 59, 640, 1, COLOR_BORDER);
    ART(ball, 20, 18, 24, 24);
    draw_text(54, 20, 20, COLOR_TEXT, "乒乓球计分器");
    char format[40];
    unsigned position = 0;
    append_uint(format, sizeof(format), &position, (unsigned)current_target());
    append_text(format, sizeof(format), &position, "分 · ");
    append_uint(format, sizeof(format), &position, (unsigned)current_best());
    append_text(format, sizeof(format), &position, "局");
    append_uint(format, sizeof(format), &position, (unsigned)wins_needed());
    append_text(format, sizeof(format), &position, "胜");
    draw_pill(405, 15, 150, 30, COLOR_ELEVATED, COLOR_TEXT, format);
    draw_text(506, 22, 14, COLOR_MUTED, "全局键退出");
}

static int tool_action(int index) {
    static const int tools[6][6] = {
        {ACT_NONE, ACT_NONE, ACT_NONE, ACT_NONE, ACT_NONE, ACT_RESET},
        {ACT_UNDO, ACT_PAUSE, ACT_SERVE, ACT_SIDES, ACT_HISTORY, ACT_RESET},
        {ACT_UNDO, ACT_CONFIRM, ACT_NONE, ACT_HISTORY, ACT_NONE, ACT_RESET},
        {ACT_NONE, ACT_HISTORY, ACT_SIDES, ACT_NONE, ACT_NONE, ACT_RESET},
        {ACT_PAUSE, ACT_HISTORY, ACT_SIDES, ACT_NONE, ACT_NONE, ACT_RESET},
        {ACT_HISTORY, ACT_AGAIN, ACT_NONE, ACT_NONE, ACT_NONE, ACT_RESET}
    };
    return tools[view][index];
}

static const char *tool_label(int action) {
    if (action == ACT_UNDO) return "撤销";
    if (action == ACT_PAUSE) return view == VIEW_PAUSED ? "继续" : "暂停";
    if (action == ACT_SERVE) return "换发";
    if (action == ACT_SIDES) return swapped ? "已换边" : "换边";
    if (action == ACT_HISTORY) return "局史";
    if (action == ACT_RESET) return reset_armed ? "确认重置" : "重置";
    if (action == ACT_CONFIRM) return "确认本局";
    if (action == ACT_AGAIN) return "再来一场";
    return "";
}

static void draw_toolbar(void) {
    for (int index = 0; index < 6; ++index) {
        int action = tool_action(index);
        if (action == ACT_NONE) continue;
        int color = action == ACT_RESET ? COLOR_RED : COLOR_TEXT;
        if (action == ACT_UNDO && !undo_state.valid) color = COLOR_MUTED;
        if (action == ACT_PAUSE && view == VIEW_PLAYING && pause_used == 3) color = COLOR_MUTED;
        draw_text_in_box(18 + index * 102, 408, 94, 64, 17, color, tool_label(action));
    }
}

static void draw_option(int x, int y, int width, const char *label, int selected) {
    hachi_rect(x, y, width, 44, selected ? 0x1d4b5c : COLOR_ELEVATED);
    hachi_rect(x, y + 42, width, 2, selected ? COLOR_GREEN : COLOR_BORDER);
    draw_text_in_box(x, y, width, 44, 18, selected ? COLOR_TEXT : COLOR_MUTED, label);
}

static void draw_setup(void) {
    ART(setup_bg, 0, 0, 640, 480);
    draw_topbar();
    draw_text(24, 78, 28, COLOR_TEXT, "开赛设置");
    draw_text(24, 112, 16, COLOR_MUTED, "选好规则，点击开始。比赛中可随时暂停。");
    draw_text(40, 160, 15, COLOR_MUTED, "赛制");
    const char *best_labels[] = {"1 局", "3 局", "5 局"};
    for (int index = 0; index < 3; ++index)
        draw_option(40 + index * 86, 184, 78, best_labels[index], index == best_index);
    draw_text(40, 240, 15, COLOR_MUTED, "每局分数");
    const char *target_labels[] = {"11 分", "15 分", "21 分"};
    for (int index = 0; index < 3; ++index)
        draw_option(40 + index * 86, 264, 78, target_labels[index], index == target_index);
    char note[40];
    unsigned position = 0;
    append_text(note, sizeof(note), &position, "先赢 ");
    append_uint(note, sizeof(note), &position, (unsigned)wins_needed());
    append_text(note, sizeof(note), &position, " 局者获胜");
    draw_text(40, 316, 13, COLOR_MUTED, note);

    draw_text(336, 160, 15, COLOR_MUTED, "规则");
    hachi_rect(336, 184, 264, 44, COLOR_ELEVATED);
    draw_text(350, 196, 17, COLOR_TEXT, serve_interval == 2 ? "每 2 分换发" : "每 1 分换发");
    hachi_rect(548, 195, 40, 22, serve_interval == 2 ? COLOR_GREEN : COLOR_BORDER);
    hachi_rect(serve_interval == 2 ? 566 : 551, 198, 16, 16, COLOR_TEXT);
    hachi_rect(336, 240, 264, 44, COLOR_ELEVATED);
    draw_text(350, 252, 17, COLOR_TEXT, "每队暂停 1 次");
    draw_pill(563, 249, 68, 26, COLOR_SURFACE, COLOR_MUTED, "60 秒");
    char deuce[40];
    position = 0;
    append_uint(deuce, sizeof(deuce), &position, (unsigned)(current_target() - 1));
    append_text(deuce, sizeof(deuce), &position, ":");
    append_uint(deuce, sizeof(deuce), &position, (unsigned)(current_target() - 1));
    append_text(deuce, sizeof(deuce), &position, " 后每分换发");
    draw_text(336, 296, 14, COLOR_MUTED, deuce);
    draw_text(336, 316, 13, COLOR_MUTED, "局末二次确认");
    draw_button(456, 344, 160, 44, "开始比赛", 1, 1);
    draw_toolbar();
}

static void draw_team(int side) {
    int x = side == SIDE_A ? 20 : 328;
    int center = x + 146;
    int color = side == SIDE_A ? COLOR_BLUE : COLOR_RED;
    hachi_rect(x + 20, 122, 9, 9, color);
    draw_text(x + 36, 116, 24, COLOR_TEXT, side == SIDE_A ? "A 方" : "B 方");
    int used = pause_used & (1 << side);
    hachi_rect(x + 100, 116, 26, 26, used ? COLOR_AMBER : COLOR_SURFACE);
    hachi_rect(x + 100, 116, 26, 1, used ? COLOR_AMBER : COLOR_BORDER);
    draw_text_in_box(x + 100, 116, 26, 26, 14, used ? COLOR_BG : COLOR_MUTED, "T");
    char games[20];
    unsigned position = 0;
    append_text(games, sizeof(games), &position, "胜局 ");
    append_uint(games, sizeof(games), &position, (unsigned)(side == SIDE_A ? games_a : games_b));
    draw_text_right(x + 272, 122, 15, COLOR_MUTED, games);
    if (server == side) ART(ball, x + 22, 154, 24, 24);
    int callout = next_callout(side);
    if (callout) draw_pill(center, 174, 82, 24, COLOR_AMBER, COLOR_BG, callout == 2 ? "赛点" : "局点");
    draw_score(side == SIDE_A ? score_a : score_b, side, center, 202);
    draw_text_center(center, 318, 16, COLOR_MUTED, "点击 +1");
    draw_text_center(center, 348, 13, COLOR_MUTED,
                     side == SIDE_A ? "SW1 加分 · 左摇杆减分" : "SW2 加分 · 右摇杆减分");
}

static void draw_playing(void) {
    ART(match_bg, 0, 0, 640, 480);
    draw_topbar();
    char status[40];
    unsigned position = 0;
    append_text(status, sizeof(status), &position, "第 ");
    append_uint(status, sizeof(status), &position, (unsigned)(completed_games() + 1));
    append_text(status, sizeof(status), &position, " 局");
    if (swapped) append_text(status, sizeof(status), &position, " · 已请求换边");
    draw_text_center(320, 74, 16, swapped ? COLOR_AMBER : COLOR_MUTED, status);
    draw_team(SIDE_A);
    draw_team(SIDE_B);
    draw_toolbar();
}

static void draw_modal_score(void) {
    draw_score(score_a, SIDE_A, 250, 210);
    draw_text_center(320, 232, 32, COLOR_MUTED, ":");
    draw_score(score_b, SIDE_B, 390, 210);
}

static void draw_confirm(void) {
    ART(overlay_bg, 0, 0, 640, 480);
    char title[40];
    unsigned position = 0;
    append_text(title, sizeof(title), &position, pending_winner == SIDE_A ? "A 方赢得本局" : "B 方赢得本局");
    draw_text_center(320, 104, 28, COLOR_TEXT, title);
    draw_text_center(320, 150, 16, COLOR_MUTED, "本局比分已锁定");
    int final_game = (pending_winner == SIDE_A ? games_a : games_b) + 1 >= wins_needed();
    draw_text_center(320, 176, 16, COLOR_MUTED, final_game ? "再次确认后将结束比赛" : "再次确认后进入下一局");
    draw_modal_score();
    draw_button(126, 330, 176, 44, final_game ? "确认比赛结果" : "确认进入下一局", 1, 1);
    draw_button(312, 330, 120, 44, "撤销本分", undo_state.valid, 0);
    draw_button(442, 330, 94, 44, "局史", 1, 0);
}

static void draw_pause(void) {
    ART(overlay_bg, 0, 0, 640, 480);
    draw_text_center(320, 104, 28, COLOR_TEXT, "比赛暂停");
    if (view == VIEW_PAUSE_PICK) {
        draw_text_center(320, 152, 16, COLOR_MUTED, "请选择使用暂停的一方");
        draw_modal_score();
        draw_button(150, 286, 150, 44, "A 方暂停", !(pause_used & 1), 0);
        draw_button(340, 286, 150, 44, "B 方暂停", !(pause_used & 2), 0);
        draw_button(150, 346, 170, 44, "继续比赛", 0, 1);
        draw_button(340, 346, 150, 44, "查看局史", 1, 0);
        return;
    }
    char line[64];
    unsigned position = 0;
    append_text(line, sizeof(line), &position, pause_side == SIDE_A ? "A 方暂停 · 剩余 " : "B 方暂停 · 剩余 ");
    append_uint(line, sizeof(line), &position, (unsigned)((pause_left_ms + 999) / 1000));
    append_text(line, sizeof(line), &position, " 秒");
    draw_text_center(320, 152, 17, COLOR_AMBER, line);
    draw_text_center(320, 180, 14, COLOR_MUTED, "比分与白色球标记已锁定");
    draw_modal_score();
    draw_button(150, 302, 170, 44, "继续比赛", 1, 1);
    draw_button(340, 302, 150, 44, "查看局史", 1, 0);
}

static void draw_over(void) {
    ART(overlay_bg, 0, 0, 640, 480);
    int winner = games_a > games_b ? SIDE_A : SIDE_B;
    char title[40];
    unsigned position = 0;
    append_text(title, sizeof(title), &position, winner == SIDE_A ? "A 方赢得比赛" : "B 方赢得比赛");
    draw_text_center(320, 104, 28, COLOR_TEXT, title);
    char format[48];
    position = 0;
    append_uint(format, sizeof(format), &position, (unsigned)current_target());
    append_text(format, sizeof(format), &position, " 分制 · ");
    append_uint(format, sizeof(format), &position, (unsigned)current_best());
    append_text(format, sizeof(format), &position, " 局 ");
    append_uint(format, sizeof(format), &position, (unsigned)wins_needed());
    append_text(format, sizeof(format), &position, " 胜");
    draw_text_center(320, 152, 16, COLOR_MUTED, format);
    char result[24];
    position = 0;
    append_uint(result, sizeof(result), &position, (unsigned)games_a);
    append_text(result, sizeof(result), &position, " : ");
    append_uint(result, sizeof(result), &position, (unsigned)games_b);
    draw_text_center(320, 208, 40, COLOR_TEXT, result);
    draw_button(126, 320, 150, 44, "再来一场", 1, 1);
    draw_button(286, 320, 110, 44, "返回设置", 1, 0);
    draw_button(406, 320, 110, 44, "局史", 1, 0);
}

static void draw_history(void) {
    ART(overlay_bg, 0, 0, 640, 480);
    draw_text_center(320, 100, 28, COLOR_TEXT, "局史");
    int count = completed_games();
    if (!count) {
        draw_text_center(320, 184, 18, COLOR_MUTED, "尚未完成任何一局");
    }
    for (int index = 0; index < count; ++index) {
        int y = 146 + index * 42;
        hachi_rect(128, y, 384, 34, COLOR_ELEVATED);
        char label[24];
        unsigned position = 0;
        append_text(label, sizeof(label), &position, "第 ");
        append_uint(label, sizeof(label), &position, (unsigned)(index + 1));
        append_text(label, sizeof(label), &position, " 局");
        draw_text(142, y + 9, 14, COLOR_MUTED, label);
        GameRecord record = history[index];
        char score[32];
        position = 0;
        if (record.a || record.b) {
            append_uint(score, sizeof(score), &position, (unsigned)record.a);
            append_text(score, sizeof(score), &position, " : ");
            append_uint(score, sizeof(score), &position, (unsigned)record.b);
        } else {
            append_text(score, sizeof(score), &position, "未存档");
        }
        draw_text_center(320, y + 8, 16, COLOR_TEXT, score);
        if (record.a || record.b)
            draw_text_right(498, y + 9, 14, record.winner == SIDE_A ? COLOR_BLUE : COLOR_RED,
                           record.winner == SIDE_A ? "A 方胜" : "B 方胜");
    }
    draw_button(240, 348, 160, 44, "返回比赛", 1, 1);
}

static void draw_toast(void) {
    if (!message_visible()) return;
    int width = (int)text_width(message, 15) + 28;
    if (width > 600) width = 600;
    int x = (640 - width) / 2;
    int y = view == VIEW_HISTORY || view == VIEW_CONFIRM || view == VIEW_PAUSE_PICK ||
        view == VIEW_PAUSED || view == VIEW_OVER ? 430 : 366;
    hachi_rect(x, y, width, 28, COLOR_ELEVATED);
    hachi_rect(x, y, width, 1, COLOR_BORDER);
    draw_text_in_box(x, y, width, 28, 15, COLOR_TEXT, message);
}

static int in_box(int x, int y, int left, int top, int width, int height) {
    return x >= left && x < left + width && y >= top && y < top + height;
}

static int toolbar_hit(int x, int y) {
    for (int index = 0; index < 6; ++index)
        if (in_box(x, y, 18 + index * 102, 408, 94, 64)) return tool_action(index);
    return ACT_NONE;
}

static void setup_touch(int x, int y) {
    if (y >= 408) {
        perform_action(toolbar_hit(x, y));
        return;
    }
    for (int index = 0; index < 3; ++index) {
        if (in_box(x, y, 40 + index * 86, 184, 78, 44)) {
            best_index = index;
            save_state();
            return;
        }
        if (in_box(x, y, 40 + index * 86, 264, 78, 44)) {
            target_index = index;
            save_state();
            return;
        }
    }
    if (in_box(x, y, 336, 184, 264, 44)) {
        serve_interval = serve_interval == 2 ? 1 : 2;
        save_state();
        return;
    }
    if (in_box(x, y, 336, 240, 264, 44)) {
        notify("每队每场可暂停 1 次，每次 60 秒");
        return;
    }
    if (in_box(x, y, 456, 344, 160, 44)) start_match();
}

static void playing_touch(int x, int y) {
    if (y >= 408) {
        perform_action(toolbar_hit(x, y));
        return;
    }
    if (in_box(x, y, 20, 102, 292, 270)) add_point(SIDE_A);
    else if (in_box(x, y, 328, 102, 292, 270)) add_point(SIDE_B);
}

static void confirm_touch(int x, int y) {
    if (in_box(x, y, 126, 330, 176, 44)) confirm_game();
    else if (in_box(x, y, 312, 330, 120, 44)) undo_point();
    else if (in_box(x, y, 442, 330, 94, 44)) show_history();
}

static void pause_touch(int x, int y) {
    if (view == VIEW_PAUSE_PICK) {
        if (in_box(x, y, 150, 286, 150, 44)) choose_pause(SIDE_A);
        else if (in_box(x, y, 340, 286, 150, 44)) choose_pause(SIDE_B);
        else if (in_box(x, y, 150, 346, 170, 44)) notify("请选择暂停方");
        else if (in_box(x, y, 340, 346, 150, 44)) show_history();
        return;
    }
    if (in_box(x, y, 150, 302, 170, 44)) resume_pause(0);
    else if (in_box(x, y, 340, 302, 150, 44)) show_history();
}

static void over_touch(int x, int y) {
    if (in_box(x, y, 126, 320, 150, 44)) start_match();
    else if (in_box(x, y, 286, 320, 110, 44)) return_to_setup();
    else if (in_box(x, y, 406, 320, 110, 44)) show_history();
}

static void history_touch(int x, int y) {
    if (in_box(x, y, 240, 348, 160, 44)) close_history();
}

static void handle_touch_up(int x, int y) {
    if (view == VIEW_SETUP) setup_touch(x, y);
    else if (view == VIEW_PLAYING) playing_touch(x, y);
    else if (view == VIEW_CONFIRM) confirm_touch(x, y);
    else if (view == VIEW_PAUSE_PICK || view == VIEW_PAUSED) pause_touch(x, y);
    else if (view == VIEW_OVER) over_touch(x, y);
    else if (view == VIEW_HISTORY) history_touch(x, y);
}

static unsigned advance_time(int elapsed_ms) {
    hachi_snapshot_t snapshot;
    if (hachi_clock_read(HACHI_CLOCK_MONOTONIC, &snapshot) == HACHI_READY) {
        unsigned sampled = (unsigned)snapshot.time_ms;
        if (!clock_primed) {
            clock_primed = 1;
            now_ms = sampled;
            return 0;
        }
        unsigned delta = sampled - now_ms;
        now_ms = sampled;
        return delta;
    }
    if (elapsed_ms < 0) elapsed_ms = 0;
    if (elapsed_ms > 80) elapsed_ms = 80;
    now_ms += (unsigned)elapsed_ms;
    return (unsigned)elapsed_ms;
}

void hachi_init(void) {
    hachi_canvas640();
    now_ms = 0;
    clock_primed = 0;
    message[0] = 0;
    cancel_touch();
    if (!restore_state()) {
        target_index = 0;
        best_index = 1;
        serve_interval = 2;
        reset_match_state();
        view = VIEW_SETUP;
    } else if (view != VIEW_SETUP) {
        notify("已恢复比赛");
    }
}

void hachi_event(int event, int x, int y) {
    if (event == HACHI_KEY_DOWN) {
        if (x >= HACHI_LEFT && x <= HACHI_B) handle_key(x);
        return;
    }
    if (event == HACHI_TOUCH_DOWN) {
        if (touch_active) touch_valid = 0;
        else {
            touch_active = 1;
            touch_valid = 1;
            touch_x = x;
            touch_y = y;
            touch_started_ms = now_ms;
        }
        return;
    }
    if (event == HACHI_TOUCH_MOVE) {
        if (touch_active && (abs_i(x - touch_x) > 14 || abs_i(y - touch_y) > 14)) touch_valid = 0;
        return;
    }
    if (event == HACHI_TOUCH_CANCEL) {
        cancel_touch();
        return;
    }
    if (event != HACHI_TOUCH_UP || !touch_active) return;
    int valid = touch_valid && abs_i(x - touch_x) <= 14 && abs_i(y - touch_y) <= 14 &&
        (unsigned)(now_ms - touch_started_ms) < 700u;
    cancel_touch();
    if (valid) handle_touch_up(x, y);
}

void hachi_frame(int elapsed_ms) {
    unsigned delta_ms = advance_time(elapsed_ms);
    if (reset_armed && (unsigned)(now_ms - reset_started_ms) >= 3000u) reset_armed = 0;
    int pause_running = view == VIEW_PAUSED ||
        (view == VIEW_HISTORY && history_return == VIEW_PAUSED);
    if (pause_running && pause_side != SIDE_NONE) {
        int before = (pause_left_ms + 999) / 1000;
        if (delta_ms >= (unsigned)pause_left_ms) {
            resume_pause(1);
        } else {
            pause_left_ms -= (int)delta_ms;
            if ((pause_left_ms + 999) / 1000 != before) save_state();
        }
    }
    if (view == VIEW_SETUP) draw_setup();
    else if (view == VIEW_PLAYING) draw_playing();
    else if (view == VIEW_CONFIRM) draw_confirm();
    else if (view == VIEW_PAUSE_PICK || view == VIEW_PAUSED) draw_pause();
    else if (view == VIEW_OVER) draw_over();
    else draw_history();
    draw_toast();
}
