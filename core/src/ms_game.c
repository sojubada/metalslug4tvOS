#include "ms_game.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MS_GRAVITY         1850.0f
#define MS_MOVE_SPEED      290.0f
#define MS_SLUG_SPEED      220.0f
#define MS_JUMP_VELOCITY   -720.0f
#define MS_BULLET_SPEED    860.0f
#define MS_START_GRACE     150    /* 스테이지 시작 문구가 떠 있는 동안 적이 쏘지 않는다 */
#define MS_INVULN_TICKS    75     /* 맞은 뒤 다시 맞지 않는 시간 */
#define MS_GRENADE_RADIUS  95.0f
#define MS_MEM_BUDGET_WARN (1500ULL * 1024ULL * 1024ULL)

static void set_diag(ms_game_state_t *st, const char *msg) {
    if (!st || !msg) return;
    snprintf(st->last_diag_note, MS_DIAG_LEN, "%s", msg);
}

void ms_recalc_resolution(ms_game_state_t *st) {
    if (!st) return;
    int pct = st->switches.render_scale_percent;
    if (pct < 100) pct = 100;
    if (pct > 200) pct = 200;

    if (!st->switches.hi_res_upscale || st->switches.safe_mode_fallback) {
        pct = 100;
        if (st->switches.safe_mode_fallback && st->switches.remaster_tier > 1) {
            st->switches.remaster_tier = 1;
        }
    }

    st->switches.render_scale_percent = pct;
    st->effective_render_scale = (float)pct / 100.0f;
    st->target_width  = (int)(MS_BASE_VIEW_WIDTH * st->effective_render_scale);
    st->target_height = (int)(MS_BASE_VIEW_HEIGHT * st->effective_render_scale);
}

void ms_set_view_width(ms_game_state_t *st, float world_units) {
    if (!st) return;
    if (world_units < 400.0f) world_units = 400.0f;
    if (world_units > MS_WORLD_WIDTH) world_units = MS_WORLD_WIDTH;
    st->view_width = world_units;
}

void ms_enemy_box(const ms_enemy_t *en, float *x, float *y, float *w, float *h) {
    float bw = 48.0f, bh = 56.0f;
    if (en->kind == MS_ENEMY_TANK)      { bw = 132.0f; bh = 72.0f; }
    else if (en->kind == MS_ENEMY_HELI) { bw = 116.0f; bh = 60.0f; }
    else if (en->kind == MS_ENEMY_BOSS_TANK || en->kind == MS_ENEMY_BOSS_CANNON) { bw = 240.0f; bh = 130.0f; }
    *x = en->x + 24.0f - bw * 0.5f;   /* 그림의 중심이 x+24 이다 */
    *y = en->y - bh;
    *w = bw;
    *h = bh;
}

static bool aabb_overlap(float ax, float ay, float aw, float ah, float bx, float by, float bw, float bh) {
    return (ax < bx + bw) && (ax + aw > bx) && (ay < by + bh) && (ay + ah > by);
}

static size_t calc_core_footprint(const ms_game_state_t *st) {
    if (!st || !st->initialized) return 0ULL;
    size_t base = sizeof(*st);
    size_t tier_mult = (st->switches.remaster_tier >= 2) ? 2ULL : 1ULL;
    double scale_area = (double)st->effective_render_scale * (double)st->effective_render_scale;
    size_t stage_buf = (size_t)((24.0 * (double)tier_mult + 16.0 * scale_area) * 1024.0 * 1024.0);
    return base + stage_buf;
}

static void spawn_particles(ms_game_state_t *st, float x, float y, int count, uint32_t color) {
    if (st->switches.safe_mode_fallback && count > 2) count = 2;
    int spawned = 0;
    for (int i = 0; i < MS_MAX_PARTICLES && spawned < count; ++i) {
        if (!st->particles[i].active) {
            int dir = (i % 2 == 0) ? 1 : -1;
            st->particles[i].active = true;
            st->particles[i].x = x;
            st->particles[i].y = y;
            st->particles[i].vx = (float)(dir * (60 + (i * 29) % 160));
            st->particles[i].vy = (float)(-120 - (i * 37) % 220);
            st->particles[i].life = 18;
            st->particles[i].color_argb = color;
            spawned++;
        }
    }
}

void ms_spawn_effect(ms_game_state_t *st, int kind, float x, float y, float scale) {
    if (!st) return;
    if (st->switches.safe_mode_fallback && kind == MS_FX_SMOKE) return;
    for (int i = 0; i < MS_MAX_EFFECTS; ++i) {
        if (!st->effects[i].active) {
            st->effects[i].active = true;
            st->effects[i].kind   = kind;
            st->effects[i].x      = x;
            st->effects[i].y      = y;
            st->effects[i].scale  = scale > 0.0f ? scale : 1.0f;
            st->effects[i].frame  = 0;
            st->effects[i].timer  = 0;
            return;
        }
    }
}

/* 이펙트 종류별 프레임 수와 한 프레임이 머무는 틱 */
static void effect_timing(int kind, int *frames, int *ticks) {
    switch (kind) {
        case MS_FX_EXPLOSION: *frames = 6; *ticks = 4; break;
        case MS_FX_IMPACT:    *frames = 4; *ticks = 3; break;
        case MS_FX_SMOKE:     *frames = 5; *ticks = 4; break;
        case MS_FX_MUZZLE:    *frames = 3; *ticks = 2; break;
        default:              *frames = 4; *ticks = 3; break;
    }
}

static void step_effects(ms_game_state_t *st) {
    for (int i = 0; i < MS_MAX_EFFECTS; ++i) {
        ms_effect_t *fx = &st->effects[i];
        if (!fx->active) continue;
        int frames = 4, ticks = 3;
        effect_timing(fx->kind, &frames, &ticks);
        fx->timer++;
        fx->frame = fx->timer / ticks;
        if (fx->frame >= frames) fx->active = false;
    }
}

static ms_bullet_t *spawn_bullet(ms_game_state_t *st, float x, float y, float vx, float vy, int dmg, bool from_player, bool is_grenade) {
    for (int i = 0; i < MS_MAX_BULLETS; ++i) {
        if (!st->bullets[i].active) {
            st->bullets[i].active = true;
            st->bullets[i].from_player = from_player;
            st->bullets[i].is_grenade = is_grenade;
            st->bullets[i].is_rocket = false;
            st->bullets[i].x = x;
            st->bullets[i].y = y;
            st->bullets[i].vx = vx;
            st->bullets[i].vy = vy;
            st->bullets[i].damage = dmg;
            st->bullets[i].ttl_frames = is_grenade ? 110 : 150;
            return &st->bullets[i];
        }
    }
    set_diag(st, "bullet pool full; dropped new projectile");
    return NULL;
}

static bool spawn_enemy_unit(ms_game_state_t *st, ms_enemy_kind_t kind, float x, float y) {
    for (int i = 0; i < MS_MAX_ENEMIES; ++i) {
        if (!st->enemies[i].active) {
            ms_enemy_t *en = &st->enemies[i];
            memset(en, 0, sizeof(*en));
            en->active = true;
            en->kind = (int)kind;
            en->x = x;
            en->y = y;
            en->base_y = y;

            switch (kind) {
                case MS_ENEMY_TANK:
                    en->vx = -25.0f; en->hp = 6; en->score_value = 500; en->ai_timer = 105; break;
                case MS_ENEMY_BUNKER_GUARD:
                    en->vx = 0.0f; en->hp = 3; en->score_value = 250; en->ai_timer = 85; break;
                case MS_ENEMY_TOWER_GUARD:
                    en->vx = 0.0f; en->hp = 3; en->score_value = 300; en->ai_timer = 80; break;
                case MS_ENEMY_PARATROOPER:
                    en->vx = 0.0f; en->vy = 22.0f; en->hp = 2; en->score_value = 200; en->ai_timer = 95; break;
                case MS_ENEMY_HELI:
                    en->vx = -35.0f; en->hp = 5; en->score_value = 450; en->ai_timer = 110; break;
                case MS_ENEMY_BOSS_TANK:
                    en->vx = -40.0f; en->hp = 50 + 10 * st->stage_index; en->score_value = 5000; en->ai_timer = 90; break;
                case MS_ENEMY_BOSS_CANNON:
                    en->vx = 0.0f; en->hp = 55 + 10 * st->stage_index; en->score_value = 6000; en->ai_timer = 90; break;
                case MS_ENEMY_INFANTRY:
                default:
                    en->vx = -65.0f; en->hp = 2; en->score_value = 100; en->ai_timer = 75; break;
            }
            en->hp += (st->stage_index - 1) * ((kind == MS_ENEMY_TANK || kind == MS_ENEMY_HELI) ? 2 : 0);
            en->max_hp = en->hp;
            en->facing = (en->vx > 0.0f) ? 1 : -1;
            return true;
        }
    }
    return false;
}

static void populate_stage_enemies(ms_game_state_t *st) {
    memset(st->enemies, 0, sizeof(st->enemies));
    spawn_enemy_unit(st, MS_ENEMY_INFANTRY,     620.0f, MS_GROUND_Y);
    spawn_enemy_unit(st, MS_ENEMY_BUNKER_GUARD, 840.0f, 455.0f);
    spawn_enemy_unit(st, MS_ENEMY_TOWER_GUARD,  1060.0f, 340.0f);
    spawn_enemy_unit(st, MS_ENEMY_TANK,         1260.0f, MS_GROUND_Y);
    spawn_enemy_unit(st, MS_ENEMY_PARATROOPER,  1440.0f, 220.0f);
    spawn_enemy_unit(st, MS_ENEMY_HELI,         1680.0f, 180.0f);

    spawn_enemy_unit(st, MS_ENEMY_INFANTRY,     2020.0f, MS_GROUND_Y);
    spawn_enemy_unit(st, MS_ENEMY_BUNKER_GUARD, 2280.0f, 455.0f);
    spawn_enemy_unit(st, MS_ENEMY_TOWER_GUARD,  2560.0f, 340.0f);
    spawn_enemy_unit(st, MS_ENEMY_TANK,         2860.0f, MS_GROUND_Y);
    spawn_enemy_unit(st, MS_ENEMY_PARATROOPER,  3120.0f, 210.0f);
    spawn_enemy_unit(st, MS_ENEMY_HELI,         3420.0f, 185.0f);
    spawn_enemy_unit(st, MS_ENEMY_TANK,         3950.0f, MS_GROUND_Y);
    spawn_enemy_unit(st, MS_ENEMY_TOWER_GUARD,  4120.0f, 340.0f);

    /* 뒤 스테이지일수록 보병이 더 나온다 */
    for (int i = 0; i < 2 * (st->stage_index - 1) && i < 8; ++i)
        spawn_enemy_unit(st, MS_ENEMY_INFANTRY, 1500.0f + 340.0f * (float)i, MS_GROUND_Y);

    spawn_enemy_unit(st, (st->stage_index % 2) ? MS_ENEMY_BOSS_TANK : MS_ENEMY_BOSS_CANNON, MS_BOSS_X, MS_GROUND_Y);
}

static void populate_hostages(ms_game_state_t *st) {
    static const float at[MS_MAX_HOSTAGES]  = { 960.0f, 1900.0f, 2700.0f, 3700.0f };
    static const int   gift[MS_MAX_HOSTAGES] = { MS_ITEM_MACHINEGUN, MS_ITEM_MEDKIT, MS_ITEM_ROCKET, MS_ITEM_MEDKIT };
    for (int i = 0; i < MS_MAX_HOSTAGES; ++i) {
        st->hostages[i].active = true;
        st->hostages[i].x = at[i];
        st->hostages[i].gift = gift[i];
        st->hostages[i].rescued = 0;
    }
}

static void drop_item(ms_game_state_t *st, int kind, float x, float y) {
    for (int i = 0; i < MS_MAX_ITEMS; ++i) {
        if (st->items[i].active) continue;
        st->items[i] = (ms_item_t){ .active = true, .kind = kind, .x = x, .y = y, .vy = -260.0f };
        return;
    }
}

void ms_game_init(ms_game_state_t *st, int stage_index, int saved_best_score, ms_switches_t initial_sw) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->stage_index = stage_index > 0 ? stage_index : 1;
    st->best_score = saved_best_score > 0 ? saved_best_score : 0;
    st->switches = initial_sw;
    if (st->switches.ui_scale_percent < 100) st->switches.ui_scale_percent = 150;
    if (st->switches.remaster_tier < 1) st->switches.remaster_tier = 1;

    st->view_width = MS_BASE_VIEW_WIDTH;
    st->player.x = 220.0f;
    st->player.y = MS_GROUND_Y;
    st->player.w = 44.0f;
    st->player.h = 64.0f;
    st->player.hp = MS_MAX_HP;
    st->player.facing = 1;
    st->player.on_ground = true;
    st->player.in_slug = false;
    st->player.slug_hp = 12;
    st->player.grenade_count = 10;

    populate_stage_enemies(st);
    populate_hostages(st);
    st->initialized = true;
    ms_recalc_resolution(st);
    st->approx_mem_bytes = calc_core_footprint(st);
    set_diag(st, "pure original init ok; hi-res graphics only");
}

void ms_release_stage_assets(ms_game_state_t *st) {
    if (!st) return;
    memset(st->bullets, 0, sizeof(st->bullets));
    memset(st->enemies, 0, sizeof(st->enemies));
    memset(st->particles, 0, sizeof(st->particles));
    memset(st->effects, 0, sizeof(st->effects));
    memset(st->items, 0, sizeof(st->items));
    memset(st->hostages, 0, sizeof(st->hostages));
    st->initialized = false;
    st->approx_mem_bytes = 0;
    set_diag(st, "stage assets released; footprint reduced");
}

static bool is_boss(const ms_enemy_t *en) {
    return en->kind == MS_ENEMY_BOSS_TANK || en->kind == MS_ENEMY_BOSS_CANNON;
}

static void clear_stage(ms_game_state_t *st) {
    st->stage_clear = true;
    st->state_timer = 0;
    st->sfx_events |= MS_SFX_CLEAR;
    for (int i = 0; i < MS_MAX_BULLETS; ++i)   /* 날아오던 탄에 클리어 뒤 죽지 않게 */
        if (!st->bullets[i].from_player) st->bullets[i].active = false;
    set_diag(st, "stage clear");
}

static void damage_enemy(ms_game_state_t *st, ms_enemy_t *en, int damage) {
    en->hp -= damage;
    en->hit_flash = 5;
    if (en->hp > 0 || en->death_timer > 0) return;
    bool big = (en->kind == MS_ENEMY_TANK || en->kind == MS_ENEMY_HELI || is_boss(en));
    float ex, ey, ew, eh;
    ms_enemy_box(en, &ex, &ey, &ew, &eh);
    en->death_timer = big ? 30 : 24;
    en->anim_timer = 0;   /* 쓰러지는 그림을 첫 장부터 */
    st->score += en->score_value;
    if (st->score > st->best_score) st->best_score = st->score;
    spawn_particles(st, ex + ew * 0.5f, ey + eh * 0.5f, 12, 0xFFFF5522);
    ms_spawn_effect(st, MS_FX_EXPLOSION, ex + ew * 0.5f, ey + eh * 0.5f, big ? 1.8f : 1.0f);
    st->sfx_events |= MS_SFX_EXPLOSION;
    if (en->kind == MS_ENEMY_TANK) drop_item(st, MS_ITEM_GRENADES, ex + ew * 0.5f, ey);
    if (en->kind == MS_ENEMY_HELI) drop_item(st, MS_ITEM_STAR, ex + ew * 0.5f, ey);
    if (is_boss(en)) {
        en->death_timer = 100;
        clear_stage(st);
    }
}

/* 수류탄은 닿거나 시간이 다 되면 터지고, 둘레의 적이 모두 다친다 */
static void explode_grenade(ms_game_state_t *st, ms_bullet_t *b) {
    b->active = false;
    bool hurts_enemies = b->from_player;
    spawn_particles(st, b->x, b->y, 8, 0xFFFF9900);
    ms_spawn_effect(st, MS_FX_EXPLOSION, b->x, b->y, 1.2f);
    st->sfx_events |= MS_SFX_EXPLOSION;
    if (!hurts_enemies) return;
    for (int e = 0; e < MS_MAX_ENEMIES; ++e) {
        ms_enemy_t *en = &st->enemies[e];
        if (!en->active || en->death_timer > 0) continue;
        float ex, ey, ew, eh;
        ms_enemy_box(en, &ex, &ey, &ew, &eh);
        if (aabb_overlap(b->x - MS_GRENADE_RADIUS, b->y - MS_GRENADE_RADIUS,
                         MS_GRENADE_RADIUS * 2.0f, MS_GRENADE_RADIUS * 2.0f, ex, ey, ew, eh))
            damage_enemy(st, en, b->damage);
    }
}

static void take_item(ms_game_state_t *st, const ms_item_t *it) {
    ms_player_t *p = &st->player;
    st->sfx_events |= MS_SFX_PICKUP;
    st->score += 100;
    switch (it->kind) {
        case MS_ITEM_MACHINEGUN: p->weapon = MS_WEAPON_MACHINEGUN; p->ammo = 150; break;
        case MS_ITEM_ROCKET:     p->weapon = MS_WEAPON_ROCKET;     p->ammo = 20;  break;
        case MS_ITEM_GRENADES:   p->grenade_count += 5; if (p->grenade_count > 99) p->grenade_count = 99; break;
        case MS_ITEM_MEDKIT:     p->hp += 2; if (p->hp > MS_MAX_HP) p->hp = MS_MAX_HP; break;
        case MS_ITEM_STAR:       st->score += 900; break;
        default: break;
    }
    if (st->score > st->best_score) st->best_score = st->score;
}

static void step_items_and_hostages(ms_game_state_t *st, float dt_sec) {
    ms_player_t *p = &st->player;
    for (int i = 0; i < MS_MAX_ITEMS; ++i) {
        ms_item_t *it = &st->items[i];
        if (!it->active) continue;
        it->timer++;
        it->vy += MS_GRAVITY * 0.5f * dt_sec;
        it->y += it->vy * dt_sec;
        if (it->y > MS_GROUND_Y) { it->y = MS_GROUND_Y; it->vy = 0.0f; }
        if (it->x < st->camera_x - 100.0f) { it->active = false; continue; }
        if (it->timer > 20 && aabb_overlap(it->x - 22.0f, it->y - 44.0f, 44.0f, 44.0f,
                                           p->x, p->y - p->h, p->w, p->h)) {
            take_item(st, it);
            it->active = false;
        }
    }
    for (int i = 0; i < MS_MAX_HOSTAGES; ++i) {
        ms_hostage_t *h = &st->hostages[i];
        if (!h->active) continue;
        if (h->rescued > 0) {
            h->rescued++;
            if (h->rescued > 60) h->x -= 240.0f * dt_sec;   /* 만세를 부르고 뒤로 달아난다 */
        } else if (aabb_overlap(h->x - 26.0f, MS_GROUND_Y - 50.0f, 52.0f, 50.0f,
                                p->x, p->y - p->h, p->w, p->h)) {
            h->rescued = 1;
            st->rescued_count++;
            st->score += 1000;
            if (st->score > st->best_score) st->best_score = st->score;
            st->sfx_events |= MS_SFX_PICKUP;
            drop_item(st, h->gift, h->x + 70.0f, MS_GROUND_Y - 40.0f);
        }
        if (h->x < st->camera_x - 100.0f) h->active = false;
    }
}

/* 보스 사격: 세 갈래 조준탄과 포물선 포탄을 번갈아 쓴다 */
static void boss_attack(ms_game_state_t *st, ms_enemy_t *en, float dx, float dy) {
    float mx = en->x + 24.0f - 130.0f, my = en->y - 96.0f;
    en->ai_timer = 85 - (st->stage_index > 5 ? 25 : st->stage_index * 5);
    ms_spawn_effect(st, MS_FX_MUZZLE, mx, my, 1.2f);
    if ((en->anim_timer / 60) % 3 == 2) {
        float t = 0.9f;   /* 0.9초 뒤 플레이어 자리에 떨어지게 */
        ms_bullet_t *b = spawn_bullet(st, mx, my, (dx + 130.0f) / t, -0.5f * MS_GRAVITY * 0.75f * t, 1, false, true);
        if (b) b->ttl_frames = 80;
        return;
    }
    float base = atan2f(dy, dx);
    for (int k = -1; k <= 1; ++k) {
        float a = base + 0.16f * (float)k;
        spawn_bullet(st, mx, my, cosf(a) * 340.0f, sinf(a) * 340.0f, 1, false, false);
    }
}

static void step_particles(ms_game_state_t *st, float dt_sec) {
    for (int i = 0; i < MS_MAX_PARTICLES; ++i) {
        ms_particle_t *pt = &st->particles[i];
        if (!pt->active) continue;
        pt->vy += MS_GRAVITY * 0.5f * dt_sec;
        pt->x += pt->vx * dt_sec;
        pt->y += pt->vy * dt_sec;
        pt->life--;
        if (pt->life <= 0) pt->active = false;
    }
}

/* 새 판을 연다. 최고 점수·화면 설정은 그대로 두고, 다음 스테이지면 점수도 잇는다 */
static void restart_stage(ms_game_state_t *st, int stage_index, int score, uint32_t input_mask) {
    ms_switches_t sw = st->switches;
    int best = st->best_score;
    float view = st->view_width;
    int weapon = st->player.weapon, ammo = st->player.ammo, grenades = st->player.grenade_count;
    bool carry = stage_index > st->stage_index;
    uint32_t sfx = st->sfx_events;
    ms_game_init(st, stage_index, best, sw);
    st->view_width = view;
    st->score = score;
    if (carry) {   /* 다음 스테이지로 무기를 들고 간다 */
        st->player.weapon = weapon;
        st->player.ammo = ammo;
        if (grenades > st->player.grenade_count) st->player.grenade_count = grenades;
    }
    st->prev_input = input_mask;   /* 누르고 있던 버튼이 새 판에서 바로 먹지 않게 */
    st->sfx_events = sfx;
}

void ms_game_step(ms_game_state_t *st, uint32_t input_mask, float dt_sec) {
    if (!st || !st->initialized) return;
    st->approx_mem_bytes = calc_core_footprint(st);

    if (st->approx_mem_bytes > MS_MEM_BUDGET_WARN) {
        st->switches.safe_mode_fallback = true;
        st->switches.hi_res_upscale = false;
        ms_recalc_resolution(st);
        set_diag(st, "memory near limit; fallback to 100% scale");
    }

    /* 소리 이벤트는 멈춰 있을 때도 비운다. 안 비우면 같은 소리가 매 프레임 되풀이된다 */
    st->sfx_events = 0;

    /* 눌린 순간에만 먹는 버튼들. 누르고 있는 동안 매 틱 뒤집히지 않게 한다 */
    uint32_t pressed = input_mask & ~st->prev_input;
    st->prev_input = input_mask;

    if (dt_sec <= 0.0f || dt_sec > 0.05f) dt_sec = MS_TICK_SEC;

    if (st->game_over) {
        ms_player_t *dead = &st->player;
        st->state_timer++;
        dead->anim_state = MS_ANIM_DEAD;
        dead->anim_timer = st->state_timer;
        dead->y += 420.0f * dt_sec;   /* 공중에서 쓰러졌으면 땅까지 떨어진다 */
        if (dead->y > MS_GROUND_Y) dead->y = MS_GROUND_Y;
        step_effects(st);
        step_particles(st, dt_sec);
        if (st->state_timer >= MS_RETRY_DELAY &&
            (pressed & (MS_INPUT_FIRE | MS_INPUT_JUMP | MS_INPUT_PAUSE))) {
            restart_stage(st, 1, 0, input_mask);
            set_diag(st, "restarted after game over");
        }
        return;
    }

    if ((pressed & MS_INPUT_PAUSE) && !st->stage_clear) st->paused = !st->paused;
    if (st->paused) return;

    if (st->stage_clear) {
        st->state_timer++;
        if (st->state_timer >= MS_CLEAR_TICKS) {
            restart_stage(st, st->stage_index + 1, st->score, input_mask);
            set_diag(st, "next stage");
            return;
        }
        input_mask = 0;
        pressed = 0;
    }

    st->tick_count++;

    ms_player_t *p = &st->player;
    if (p->fire_cooldown > 0) p->fire_cooldown--;
    if (p->invuln_frames > 0) p->invuln_frames--;

    if (pressed & MS_INPUT_SLUG_TOGGLE) {
        if (p->slug_hp > 0) {
            p->in_slug = !p->in_slug;
            p->w = p->in_slug ? 74.0f : 44.0f;
            p->h = p->in_slug ? 68.0f : 64.0f;
            st->sfx_events |= MS_SFX_SLUG;
            set_diag(st, p->in_slug ? "boarded metal slug" : "exited metal slug");
        }
    }

    float move_speed = p->in_slug ? MS_SLUG_SPEED : MS_MOVE_SPEED;
    p->vx = 0.0f;
    if (input_mask & MS_INPUT_LEFT)  { p->vx = -move_speed; p->facing = -1; }
    if (input_mask & MS_INPUT_RIGHT) { p->vx =  move_speed; p->facing =  1; }

    if ((pressed & MS_INPUT_JUMP) && p->on_ground) {
        p->vy = MS_JUMP_VELOCITY;
        p->on_ground = false;
        st->sfx_events |= MS_SFX_JUMP;
    }

    p->vy += MS_GRAVITY * dt_sec;
    p->x += p->vx * dt_sec;
    p->y += p->vy * dt_sec;

    if (p->x < st->camera_x + 40.0f) p->x = st->camera_x + 40.0f;
    if (p->x > MS_WORLD_WIDTH - p->w) p->x = MS_WORLD_WIDTH - p->w;
    for (int i = 0; i < MS_MAX_ENEMIES; ++i) {   /* 보스를 지나쳐 갈 수 없다 */
        const ms_enemy_t *en = &st->enemies[i];
        if (!en->active || !is_boss(en) || en->death_timer > 0) continue;
        float ex, ey, ew, eh;
        ms_enemy_box(en, &ex, &ey, &ew, &eh);
        if (p->x + p->w > ex - 20.0f) p->x = ex - 20.0f - p->w;
    }
    if (p->y >= MS_GROUND_Y) { p->y = MS_GROUND_Y; p->vy = 0.0f; p->on_ground = true; }

    float target_cam = p->x - st->view_width * 0.34f;
    if (target_cam > st->camera_x) st->camera_x = target_cam;
    if (st->camera_x > MS_WORLD_WIDTH - st->view_width) st->camera_x = MS_WORLD_WIDTH - st->view_width;
    if (st->camera_x < 0.0f) st->camera_x = 0.0f;

    /* 원작 순수 사격: 위 방향키를 누른 상태면 상단 발사, 아니면 정면 발사 (각도 스냅/자동 락온 없음) */
    if ((input_mask & MS_INPUT_FIRE) && p->fire_cooldown == 0) {
        bool special = !p->in_slug && p->weapon != MS_WEAPON_RIFLE && p->ammo > 0;
        bool rocket  = special && p->weapon == MS_WEAPON_ROCKET;
        int  dmg     = p->in_slug ? 3 : (rocket ? 5 : 1);
        float speed  = rocket ? MS_BULLET_SPEED * 0.8f : MS_BULLET_SPEED;
        ms_bullet_t *shot;
        if (input_mask & MS_INPUT_UP) {
            shot = spawn_bullet(st, p->x + p->w * 0.5f, p->y - p->h - 6.0f, 0.0f, -speed, dmg, true, false);
            p->fired_up = true;
            ms_spawn_effect(st, MS_FX_MUZZLE, p->x + p->w * 0.5f, p->y - p->h - 10.0f, 0.7f);
        } else {
            float bx = (p->facing > 0) ? (p->x + p->w + 6.0f) : (p->x - 14.0f);
            float by = p->y - p->h * (p->in_slug ? 0.65f : 0.55f);
            if (p->in_slug) bx += (float)p->facing * 24.0f;   /* 포신 끝 */
            shot = spawn_bullet(st, bx, by, (float)p->facing * speed, 0.0f, dmg, true, false);
            p->fired_up = false;
            ms_spawn_effect(st, MS_FX_MUZZLE, bx, by, 0.7f);
        }
        if (shot) shot->is_rocket = rocket;
        p->fire_cooldown = p->in_slug ? 7 : 9;
        if (special) {
            p->fire_cooldown = rocket ? 24 : 5;
            if (--p->ammo <= 0) { p->ammo = 0; p->weapon = MS_WEAPON_RIFLE; }
        }
        p->muzzle_timer  = 7;
        st->sfx_events |= MS_SFX_SHOOT;
    }

    if ((pressed & MS_INPUT_GRENADE) && p->grenade_count > 0 && p->fire_cooldown == 0) {
        p->grenade_count--;
        p->fire_cooldown = 18;
        st->sfx_events |= MS_SFX_GRENADE;
        spawn_bullet(st, p->x + p->w * 0.5f, p->y - p->h * 0.7f,
                     (float)p->facing * 360.0f, -460.0f, 6, true, true);
    }

    for (int i = 0; i < MS_MAX_BULLETS; ++i) {
        ms_bullet_t *b = &st->bullets[i];
        if (!b->active) continue;
        if (b->is_grenade) b->vy += MS_GRAVITY * 0.75f * dt_sec;
        b->x += b->vx * dt_sec;
        b->y += b->vy * dt_sec;
        b->ttl_frames--;

        if (b->is_grenade && !b->from_player && b->y >= MS_GROUND_Y) b->ttl_frames = 0;   /* 적 포탄은 땅에 닿으면 터진다 */
        if (b->is_grenade && b->y >= MS_GROUND_Y) {
            b->y = MS_GROUND_Y;
            b->vy = -b->vy * 0.35f;
            b->vx *= 0.65f;
        }

        if (b->ttl_frames <= 0 ||
            b->x < st->camera_x - 200.0f || b->x > st->camera_x + st->view_width + (b->from_player ? 20.0f : 200.0f) ||
            b->y < -120.0f || b->y > MS_BASE_VIEW_HEIGHT + 120.0f) {
            if (b->is_grenade && b->ttl_frames <= 0) explode_grenade(st, b);
            b->active = false;
            continue;
        }

        if (b->from_player) {
            for (int e = 0; e < MS_MAX_ENEMIES; ++e) {
                ms_enemy_t *en = &st->enemies[e];
                if (!en->active || en->death_timer > 0) continue;
                float ex, ey, ew, eh;
                ms_enemy_box(en, &ex, &ey, &ew, &eh);
                if (aabb_overlap(b->x - 10.0f, b->y - 10.0f, 20.0f, 20.0f, ex, ey, ew, eh)) {
                    if (b->is_grenade || b->is_rocket) {
                        explode_grenade(st, b);
                    } else {
                        b->active = false;
                        spawn_particles(st, b->x, b->y, 5, 0xFFFFDD33);
                        ms_spawn_effect(st, MS_FX_IMPACT, b->x, b->y, 0.6f);
                        damage_enemy(st, en, b->damage);
                    }
                    break;
                }
            }
        } else {
            if (p->invuln_frames == 0 &&
                aabb_overlap(b->x - 6.0f, b->y - 6.0f, 12.0f, 12.0f,
                             p->x, p->y - p->h, p->w, p->h)) {
                b->active = false;
                p->invuln_frames = MS_INVULN_TICKS;
                st->sfx_events |= MS_SFX_HIT;
                if (p->in_slug) {
                    p->slug_hp -= b->damage;
                    if (p->slug_hp <= 0) {
                        p->slug_hp = 0; p->in_slug = false; p->w = 44.0f; p->h = 64.0f;
                        spawn_particles(st, p->x + 20.0f, p->y - 30.0f, 12, 0xFFFF3300);
                        set_diag(st, "metal slug destroyed; ejected player");
                    }
                } else {
                    p->hp -= b->damage;
                    if (p->hp <= 0) {
                        p->hp = 0; st->game_over = true; st->state_timer = 0;
                        st->sfx_events |= MS_SFX_GAMEOVER;
                        set_diag(st, "player hp reached zero; game over");
                    }
                }
            }
        }
    }

    /* 한꺼번에 날아오는 적 탄 수를 묶는다. 뒤 스테이지로 갈수록 는다. 시작 직후에는 쏘지 않는다 */
    int shots = 0, max_shots = 1 + st->stage_index;
    if (max_shots > 6) max_shots = 6;
    for (int i = 0; i < MS_MAX_BULLETS; ++i)
        if (st->bullets[i].active && !st->bullets[i].from_player) shots++;
    bool hold_fire = st->tick_count < MS_START_GRACE;

    for (int i = 0; i < MS_MAX_ENEMIES; ++i) {
        ms_enemy_t *en = &st->enemies[i];
        if (!en->active) continue;
        if (en->hit_flash > 0) en->hit_flash--;
        if (en->death_timer > 0) {
            en->death_timer--;
            en->anim_timer++;
            if (en->death_timer == 0) en->active = false;
            continue;   /* 쓰러지는 동안에는 움직이거나 쏘지 않는다 */
        }
        en->anim_timer++;
        /* 뒤로 지나간 적은 없애고, 아직 화면에 들어오지 않은 적은 재워 둔다 */
        if (en->x < st->camera_x - 200.0f) { en->active = false; continue; }
        if (en->x > st->camera_x + st->view_width + 60.0f) continue;

        if (en->kind == MS_ENEMY_PARATROOPER) {
            en->y += en->vy * dt_sec;
            if (en->y >= MS_GROUND_Y) { en->y = MS_GROUND_Y; en->vy = 0.0f; en->vx = -55.0f; }
        } else if (en->kind == MS_ENEMY_HELI) {
            en->x += en->vx * dt_sec;
            en->y = en->base_y + sinf((float)st->tick_count * 0.08f) * 14.0f;
        } else {
            en->x += en->vx * dt_sec;
        }
        if (is_boss(en)) {
            if (en->x + 24.0f < st->camera_x + st->view_width) st->boss_fight = true;
            if (en->x < MS_BOSS_X - 150.0f) en->vx = fabsf(en->vx);
            if (en->x > MS_BOSS_X + 60.0f)  en->vx = -fabsf(en->vx);
        }
        float to_player = (p->x + p->w * 0.5f) - (en->x + 24.0f);
        bool on_foot = en->y >= MS_GROUND_Y &&
                       (en->kind == MS_ENEMY_INFANTRY || en->kind == MS_ENEMY_PARATROOPER);
        /* 보병은 플레이어를 지나치면 돌아선다. 뒤로 쏘며 걸어가지 않게 한다 */
        if (on_foot && en->vx * to_player < 0.0f && fabsf(to_player) > 90.0f) en->vx = -en->vx;
        if (is_boss(en))                  en->facing = -1;   /* 후진해도 포는 플레이어 쪽 */
        else if (en->vx != 0.0f)          en->facing = (en->vx > 0.0f) ? 1 : -1;
        else if (fabsf(to_player) > 4.0f) en->facing = (to_player > 0.0f) ? 1 : -1;

        en->ai_timer--;
        bool on_screen = en->x + 24.0f > st->camera_x && en->x + 24.0f < st->camera_x + st->view_width;
        /* 화면 밖에서는 쏘지 않는다. 전차·헬기는 앞쪽으로만 쏜다 */
        bool can_aim = en->vx == 0.0f || on_foot || to_player * (float)en->facing > 0.0f;
        if (en->ai_timer <= 0 && !hold_fire && (shots < max_shots || is_boss(en)) && on_screen && can_aim && !st->stage_clear && !st->game_over) {
            en->ai_timer = (en->kind == MS_ENEMY_TANK || en->kind == MS_ENEMY_HELI) ? 150 : 130;
            shots++;
            float dx = (p->x + p->w * 0.5f) - (en->x + 24.0f);
            float dy = (p->y - p->h * 0.5f) - (en->y - 28.0f);
            float dist = sqrtf(dx * dx + dy * dy);
            if (dist < 1.0f) dist = 1.0f;
            if (is_boss(en)) { boss_attack(st, en, dx, dy); continue; }
            spawn_bullet(st, en->x + 24.0f, en->y - 28.0f,
                         (dx / dist) * 320.0f, (dy / dist) * 320.0f, 1, false, false);
        }
    }

    /* 플레이어 애니메이션 상태 결정 — 렌더러는 이 값만 보고 시트를 고른다 */
    {
        int prev = p->anim_state;
        int next;
        if (st->game_over)            next = MS_ANIM_DEAD;
        else if (p->muzzle_timer > 0) next = p->fired_up ? MS_ANIM_FIRE_UP : MS_ANIM_FIRE;
        else if (p->invuln_frames > MS_INVULN_TICKS - 7) next = MS_ANIM_HIT;
        else if (!p->on_ground)       next = (p->vy < 0.0f) ? MS_ANIM_JUMP : MS_ANIM_FALL;
        else if (p->vx != 0.0f)       next = MS_ANIM_RUN;
        else                          next = MS_ANIM_IDLE;
        p->anim_state = next;
        p->anim_timer = (next == prev) ? p->anim_timer + 1 : 0;
        if (p->muzzle_timer > 0) p->muzzle_timer--;
        /* 달릴 때 발밑 흙먼지 */
        if (next == MS_ANIM_RUN && (p->anim_timer % 14) == 0)
            ms_spawn_effect(st, MS_FX_SMOKE, p->x + p->w * 0.5f, p->y, 0.5f);
    }

    step_items_and_hostages(st, dt_sec);
    step_effects(st);
    step_particles(st, dt_sec);
}

size_t ms_export_prefs_blob(const ms_game_state_t *st, uint8_t *out_buf, size_t cap) {
    if (!st || !out_buf || cap < 16) return 0;
    uint32_t magic = 0x4D534F52u; /* "MSOR" Original */
    uint32_t best  = (uint32_t)(st->best_score > 0 ? st->best_score : 0);
    uint8_t flags  = (uint8_t)((st->switches.safe_mode_fallback ? 1 : 0) |
                               (st->switches.high_contrast_hud ? 2 : 0) |
                               (st->switches.sound_enabled ? 4 : 0) |
                               (st->switches.hi_res_upscale ? 8 : 0));
    uint8_t ui_pct  = (uint8_t)(st->switches.ui_scale_percent > 250 ? 250 : st->switches.ui_scale_percent);
    uint8_t rnd_pct = (uint8_t)(st->switches.render_scale_percent > 200 ? 200 : st->switches.render_scale_percent);
    uint8_t tier    = (uint8_t)(st->switches.remaster_tier >= 2 ? 2 : 1);

    memcpy(out_buf + 0, &magic, sizeof(magic));
    memcpy(out_buf + 4, &best, sizeof(best));
    out_buf[8] = flags; out_buf[9] = ui_pct; out_buf[10] = rnd_pct; out_buf[11] = tier;
    out_buf[12] = 0; out_buf[13] = 0; out_buf[14] = 0; out_buf[15] = 0;
    return 16;
}

bool ms_import_prefs_blob(ms_game_state_t *st, const uint8_t *in_buf, size_t len) {
    if (!st || !in_buf || len < 12) return false;
    uint32_t magic = 0, best = 0;
    memcpy(&magic, in_buf + 0, sizeof(magic));
    if (magic != 0x4D534F52u) return false;
    memcpy(&best, in_buf + 4, sizeof(best));
    st->best_score = (int)best;
    st->switches.safe_mode_fallback   = (in_buf[8] & 1) != 0;
    st->switches.high_contrast_hud    = (in_buf[8] & 2) != 0;
    st->switches.sound_enabled        = (in_buf[8] & 4) != 0;
    st->switches.hi_res_upscale       = (in_buf[8] & 8) != 0;
    st->switches.ui_scale_percent     = in_buf[9] >= 100 ? (int)in_buf[9] : 150;
    st->switches.render_scale_percent = in_buf[10] >= 100 ? (int)in_buf[10] : 150;
    st->switches.remaster_tier        = in_buf[11] == 2 ? 2 : 1;
    ms_recalc_resolution(st);
    return true;
}
