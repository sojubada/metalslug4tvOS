/* 게임 규칙 시험. 실행: cc -Icore/include core/src/ms_game.c tests/core_test.c -lm -o /tmp/t && /tmp/t */
#include "ms_game.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("실패 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static ms_game_state_t g;
static const ms_switches_t SW = { .high_contrast_hud = true, .sound_enabled = true, .ui_scale_percent = 150,
                                  .hi_res_upscale = true, .render_scale_percent = 200, .remaster_tier = 2 };

static void fresh(int stage) { ms_game_init(&g, stage, 0, SW); ms_set_view_width(&g, 1230.0f); }
static void no_enemies(void) { memset(g.enemies, 0, sizeof g.enemies); }
static void run(uint32_t in, int n) { while (n--) ms_game_step(&g, in, MS_TICK_SEC); }

static ms_enemy_t *boss(void) {
    for (int i = 0; i < MS_MAX_ENEMIES; i++)
        if (g.enemies[i].active && g.enemies[i].kind >= MS_ENEMY_BOSS_TANK) return &g.enemies[i];
    return NULL;
}

int main(void) {
    /* 누르고 있어도 일시정지·탑승·점프는 한 번만 */
    fresh(1);
    run(MS_INPUT_PAUSE, 16); CHECK(g.paused);
    run(0, 1); run(MS_INPUT_PAUSE, 15); CHECK(!g.paused);
    run(0, 1); run(MS_INPUT_SLUG_TOGGLE, 10); CHECK(g.player.in_slug);
    fresh(1); no_enemies();
    run(MS_INPUT_JUMP, 120); CHECK(g.player.on_ground);

    /* 멈춘 동안 소리가 되풀이되지 않는다 */
    fresh(1); run(MS_INPUT_FIRE, 1); CHECK(g.sfx_events & MS_SFX_SHOOT);
    run(MS_INPUT_PAUSE, 1); CHECK(g.paused && g.sfx_events == 0);

    /* 끝까지 걸어도 플레이어는 화면 안에 있고, 보스를 지나치지 못한다 */
    fresh(1);
    for (int i = 0; i < 1500; i++) {
        g.player.hp = 5; run(MS_INPUT_RIGHT, 1);
        CHECK(g.player.x - g.camera_x + g.player.w <= g.view_width);
        if (fails) break;
    }
    CHECK(g.boss_fight && boss() && !g.stage_clear);

    /* 화면 밖의 적은 쏘지 않는다 */
    fresh(1); no_enemies();
    g.enemies[0] = (ms_enemy_t){ .active = true, .kind = MS_ENEMY_TOWER_GUARD, .x = 1270, .y = 340, .hp = 3, .ai_timer = 5 };
    run(0, 60);
    for (int i = 0; i < MS_MAX_BULLETS; i++) CHECK(!g.bullets[i].active);

    /* 보병은 지나친 뒤 돌아선다 */
    fresh(1); no_enemies();
    g.enemies[0] = (ms_enemy_t){ .active = true, .kind = MS_ENEMY_INFANTRY, .x = 60, .y = MS_GROUND_Y, .vx = -65, .hp = 2, .ai_timer = 999 };
    run(0, 5); CHECK(g.enemies[0].facing == 1);

    /* 수류탄은 둘레의 적을 다치게 한다 */
    fresh(1); no_enemies();
    for (int i = 0; i < 2; i++)
        g.enemies[i] = (ms_enemy_t){ .active = true, .kind = MS_ENEMY_BUNKER_GUARD, .x = 480 + 60 * i, .y = MS_GROUND_Y, .hp = 3, .ai_timer = 999 };
    run(MS_INPUT_GRENADE, 1); run(0, 130);
    CHECK(!g.enemies[0].active && !g.enemies[1].active);

    /* 포로를 구하면 아이템이 나오고, 주우면 무기가 바뀌고, 다 쓰면 소총으로 돌아온다 */
    fresh(1); no_enemies();
    run(MS_INPUT_RIGHT, 220); CHECK(g.rescued_count == 1);
    CHECK(g.player.weapon == MS_WEAPON_MACHINEGUN && g.player.ammo == 150);
    run(MS_INPUT_FIRE, 150 * 5 + 5); CHECK(g.player.weapon == MS_WEAPON_RIFLE && g.player.ammo == 0);

    /* 보스를 잡으면 클리어, 다음 스테이지는 다른 보스 */
    for (int stage = 1; stage <= 2; stage++) {
        fresh(stage); g.player.x = 4000; g.score = 700;
        for (int i = 0; i < 4000 && !g.stage_clear; i++) { g.player.hp = 5; run(MS_INPUT_FIRE, 1); }
        CHECK(g.stage_clear);
        int score = g.score;
        run(0, MS_CLEAR_TICKS + 1);
        CHECK(!g.stage_clear && g.stage_index == stage + 1 && g.score == score && g.view_width == 1230.0f && g.player.x < 300);
        CHECK(boss() && boss()->kind == (stage == 1 ? MS_ENEMY_BOSS_CANNON : MS_ENEMY_BOSS_TANK));
    }

    /* 게임 오버 뒤: 누르고 있던 발사로는 안 되고, 새로 눌러야 다시 시작 */
    fresh(1); g.player.hp = 1;
    for (int i = 0; i < 6000 && !g.game_over; i++) run(MS_INPUT_FIRE & 0, 1);
    CHECK(g.game_over);
    run(MS_INPUT_FIRE, 200); CHECK(g.game_over && g.sfx_events == 0);
    run(0, 1); run(MS_INPUT_FIRE, 1); CHECK(!g.game_over && g.player.hp == MS_MAX_HP && g.score == 0);

    /* 저장값 왕복 */
    uint8_t blob[16]; ms_game_state_t r; memset(&r, 0, sizeof r);
    g.best_score = 12345;
    CHECK(ms_export_prefs_blob(&g, blob, sizeof blob) == 16 && ms_import_prefs_blob(&r, blob, 16) && r.best_score == 12345);

    /* 아무 입력이나 오래 넣어도 상태가 망가지지 않는다 */
    unsigned s = 7; fresh(1);
    for (int i = 0; i < 400000; i++) {
        if (i % 9 == 0) s = s * 1103515245u + 12345u;
        run((s >> 8) & 0x7F, 1);
        if (!(isfinite(g.player.x) && g.player.x >= 0 && g.player.x <= MS_WORLD_WIDTH && g.player.y <= MS_GROUND_Y && g.player.hp >= 0)) { CHECK(!"상태가 범위를 벗어남"); break; }
    }
    printf(fails ? "실패 %d건\n" : "모두 통과\n", fails);
    return fails != 0;
}
