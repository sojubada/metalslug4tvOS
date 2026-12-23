#import "TVOSGameBridge.h"
#import "MSSprite.h"
#import "MSLog.h"
#import <QuartzCore/QuartzCore.h>
#import <math.h>

static NSString *const kMSOrigPrefsBlobKey = @"com.tvos166.metalslug.original.prefs.v1";

/* 화면 구성
 *
 * 게임 세계의 지면은 y=540 이다. 그 지면을 화면 높이의 78% 지점에 놓고 그만큼
 * 확대한다. 16:9 화면에서 가로로 보이는 세계는 약 1230 단위이고, 이 값을 코어에
 * 알려 카메라·적의 등장·탄 정리가 보이는 화면과 어긋나지 않게 한다.
 */
static const CGFloat kGroundScreenRatio = 0.78;

/// 재생/일시정지를 이만큼 누르고 있으면 장갑차에 타거나 내린다 (초)
static const NSTimeInterval kLongPress = 0.45;

@implementation TVOSGameView {
    MSSpriteSheet *_shRun, *_shJump, *_shFire, *_shHit;
    MSSpriteSheet *_shEnemyRun, *_shEnemyAttack, *_shEnemyDeath, *_shGrenadier, *_shPara;
    MSSpriteSheet *_shTank, *_shHeli, *_shSlug, *_shBunker, *_shBossTank, *_shBossCannon;
    MSSpriteSheet *_shExplosion, *_shMuzzle, *_shBullets, *_shSmoke, *_shImpact;
    MSSpriteSheet *_shGround, *_shBGFar, *_shBGMid, *_shDigits, *_shIcons, *_shItems, *_shHostage;
    BOOL _sheetsReady;

    CAGradientLayer *_sky;
    CALayer *_stage;                       // 스프라이트 레이어가 들어가는 곳
    NSMutableArray<CALayer *> *_pool;      // 그린 순서가 곧 앞뒤 순서
    NSUInteger _used;
    UILabel *_title, *_subtitle;

    uint32_t _latched;                     // 눌린 순간을 놓치지 않으려고 잡아 둔 버튼
    NSTimeInterval _playPauseAt;
    BOOL _menuTaken;
}

- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.backgroundColor = [UIColor blackColor];
        self.clipsToBounds = YES;
        _pool = [NSMutableArray array];

        _sky = [CAGradientLayer layer];    // 위는 짙은 청보라, 아래는 사막 노을
        _sky.colors = @[(id)[UIColor colorWithRed:0.17 green:0.21 blue:0.38 alpha:1].CGColor,
                        (id)[UIColor colorWithRed:0.52 green:0.42 blue:0.46 alpha:1].CGColor,
                        (id)[UIColor colorWithRed:0.93 green:0.66 blue:0.37 alpha:1].CGColor];
        _sky.locations = @[@0, @0.55, @1];
        [self.layer addSublayer:_sky];
        _stage = [CALayer layer];
        [self.layer addSublayer:_stage];

        _title = [self makeLabel:84 weight:UIFontWeightHeavy];
        _subtitle = [self makeLabel:38 weight:UIFontWeightSemibold];
    }
    return self;
}

- (UILabel *)makeLabel:(CGFloat)size weight:(UIFontWeight)weight {
    UILabel *l = [[UILabel alloc] init];
    l.font = [UIFont systemFontOfSize:size weight:weight];
    l.textColor = [UIColor whiteColor];
    l.textAlignment = NSTextAlignmentCenter;
    l.numberOfLines = 0;
    l.shadowColor = [UIColor blackColor];
    l.shadowOffset = CGSizeMake(3, 3);
    l.hidden = YES;
    [self addSubview:l];
    return l;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGSize sz = self.bounds.size;
    if (sz.height <= 0) return;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _sky.frame = CGRectMake(0, 0, sz.width, sz.height * kGroundScreenRatio);
    _stage.frame = self.bounds;
    [CATransaction commit];
    _title.frame = CGRectMake(0, sz.height * 0.32, sz.width, 110);
    _subtitle.frame = CGRectMake(sz.width * 0.1, sz.height * 0.32 + 110, sz.width * 0.8, 110);
    if (self.gameState) ms_set_view_width(self.gameState, (float)(sz.width / [self worldScale]));
}

- (BOOL)canBecomeFocused { return YES; }

- (void)loadSheetsIfNeeded {
    if (_sheetsReady) return;
    MSSpriteStore *st = [MSSpriteStore shared];
    _shRun         = [st sheet:@"Character/Player/Run" frames:6];
    _shJump        = [st sheet:@"Character/Player/Jump" frames:3];
    _shFire        = [st sheet:@"Character/Player/Fire" frames:4];
    _shHit         = [st sheet:@"Character/Player/Hit" frames:4];
    _shEnemyRun    = [st sheet:@"Character/Enemy/Soldier/Soldier_Run" frames:4];
    _shEnemyAttack = [st sheet:@"Character/Enemy/Soldier/Soldier_Attack" frames:3];
    _shEnemyDeath  = [st sheet:@"Character/Enemy/Soldier/Soldier_Death" frames:4];
    _shGrenadier   = [st sheet:@"Character/Enemy/Soldier/Grenadier" frames:3];
    _shPara        = [st sheet:@"Character/Enemy/Soldier/Paratrooper" frames:2];
    _shTank        = [st sheet:@"Character/Enemy/Vehicle/Tank" frames:1];
    _shHeli        = [st sheet:@"Character/Enemy/Vehicle/Heli" frames:2];
    _shSlug        = [st sheet:@"Vehicle/Player/Slug" frames:1];
    _shBunker      = [st sheet:@"Map/Bunker" frames:1];
    _shExplosion   = [st sheet:@"WeaponSFX/Explosion" frames:6];
    _shMuzzle      = [st sheet:@"WeaponSFX/Muzzle" frames:3];
    _shBullets     = [st sheet:@"WeaponSFX/Bullets" frames:4];
    _shSmoke       = [st sheet:@"WeaponSFX/Smoke" frames:5];
    _shImpact      = [st sheet:@"WeaponSFX/Impact" frames:4];
    _shGround      = [st sheet:@"Map/Ground_Tile" frames:1];
    _shBGFar       = [st sheet:@"Map/BG_Far" frames:1];
    _shBGMid       = [st sheet:@"Map/BG_Mid" frames:6];
    _shDigits      = [st sheet:@"UI/Font_Numbers" frames:10];
    _shIcons       = [st sheet:@"UI/HUD_Icons" frames:5];
    _shItems       = [st sheet:@"Item/Items" frames:8];
    _shHostage     = [st sheet:@"Item/Hostage" frames:3];
    _shBossTank    = [st sheet:@"Character/Boss/Boss_Tank" frames:1];
    _shBossCannon  = [st sheet:@"Character/Boss/Boss_Cannon" frames:1];
    _sheetsReady = YES;
}

#pragma mark - 설정 저장

- (void)loadPreferencesFromDefaults {
    if (!self.gameState) return;
    NSData *data = [[NSUserDefaults standardUserDefaults] dataForKey:kMSOrigPrefsBlobKey];
    if (data && data.length >= 12) {
        BOOL ok = ms_import_prefs_blob(self.gameState, (const uint8_t *)data.bytes, data.length);
        [MSLog info:MSLogCatPrefs fmt:@"설정 복원 len=%lu ok=%d", (unsigned long)data.length, ok];
    } else {
        [MSLog info:MSLogCatPrefs fmt:@"저장된 설정이 없다 — 기본값으로 시작"];
    }
}

- (void)savePreferencesToDefaults {
    if (!self.gameState) return;
    uint8_t buf[16] = {0};
    size_t n = ms_export_prefs_blob(self.gameState, buf, sizeof(buf));
    if (n > 0) {
        NSData *data = [NSData dataWithBytes:buf length:n];
        [[NSUserDefaults standardUserDefaults] setObject:data forKey:kMSOrigPrefsBlobKey];
        [[NSUserDefaults standardUserDefaults] synchronize];
        [MSLog info:MSLogCatPrefs fmt:@"설정 저장 len=%zu best=%d", n, self.gameState->best_score];
    } else {
        [MSLog error:MSLogCatPrefs domain:@"MSPrefs" code:1 msg:@"설정 직렬화 실패 (0바이트)"];
    }
}

#pragma mark - 입력

- (void)toggleSound {
    ms_game_state_t *st = self.gameState;
    if (!st) return;
    st->switches.sound_enabled = !st->switches.sound_enabled;
    [self savePreferencesToDefaults];
    [MSLog info:MSLogCatInput fmt:@"소리 %@", st->switches.sound_enabled ? @"켬" : @"끔"];
}

- (void)clearInput {
    self.activeInputMask = 0;
    _latched = 0;
    _playPauseAt = 0;
}

- (void)press:(uint32_t)bit down:(BOOL)down {
    if (down) { self.activeInputMask |= bit; _latched |= bit; }
    else self.activeInputMask &= ~bit;
}

- (uint32_t)pollCombinedInputMask {
    uint32_t mask = self.activeInputMask | _latched;
    _latched = 0;
    for (GCController *ctrl in [GCController controllers]) {
        GCExtendedGamepad *gp = ctrl.extendedGamepad;
        if (gp) {
            if (gp.dpad.left.isPressed || gp.leftThumbstick.xAxis.value < -0.35f)  mask |= MS_INPUT_LEFT;
            if (gp.dpad.right.isPressed || gp.leftThumbstick.xAxis.value > 0.35f)  mask |= MS_INPUT_RIGHT;
            if (gp.dpad.up.isPressed || gp.leftThumbstick.yAxis.value > 0.45f)     mask |= MS_INPUT_UP;
            if (gp.buttonA.isPressed) mask |= MS_INPUT_JUMP;
            if (gp.buttonX.isPressed || gp.rightTrigger.isPressed) mask |= MS_INPUT_FIRE;
            if (gp.buttonB.isPressed) mask |= MS_INPUT_GRENADE;
            if (gp.buttonY.isPressed) mask |= MS_INPUT_SLUG_TOGGLE;
            if (gp.buttonMenu.isPressed) mask |= MS_INPUT_PAUSE;
            continue;
        }
        GCMicroGamepad *mg = ctrl.microGamepad;   // Siri Remote 의 터치면
        if (mg) {
            mg.reportsAbsoluteDpadValues = YES;
            if (mg.buttonA.isPressed) mask |= MS_INPUT_FIRE;   // 게임패드와 함께 쓸 때도 가운데 버튼이 먹게
            float x = mg.dpad.xAxis.value, y = mg.dpad.yAxis.value;
            if (x < -0.35f) mask |= MS_INPUT_LEFT;
            if (x >  0.35f) mask |= MS_INPUT_RIGHT;
            if (y >  0.60f && fabsf(x) < 0.35f) mask |= MS_INPUT_UP;
        }
    }
    return mask;
}

/// 글쇠는 자리(keyCode)로 가린다. 글자로 가리면 한글 자판일 때 A 가 'ㅁ' 이 되어 먹지 않는다.
- (uint32_t)bitForKey:(UIKeyboardHIDUsage)code {
    switch (code) {
        case UIKeyboardHIDUsageKeyboardA: case UIKeyboardHIDUsageKeyboardLeftArrow:     return MS_INPUT_LEFT;
        case UIKeyboardHIDUsageKeyboardD: case UIKeyboardHIDUsageKeyboardRightArrow:    return MS_INPUT_RIGHT;
        case UIKeyboardHIDUsageKeyboardUpArrow:                                         return MS_INPUT_UP;
        case UIKeyboardHIDUsageKeyboardW: case UIKeyboardHIDUsageKeyboardSpacebar:      return MS_INPUT_JUMP;
        case UIKeyboardHIDUsageKeyboardJ: case UIKeyboardHIDUsageKeyboardZ:             return MS_INPUT_FIRE;
        case UIKeyboardHIDUsageKeyboardK: case UIKeyboardHIDUsageKeyboardX:             return MS_INPUT_GRENADE;
        case UIKeyboardHIDUsageKeyboardE: case UIKeyboardHIDUsageKeyboardReturnOrEnter: return MS_INPUT_SLUG_TOGGLE;
        case UIKeyboardHIDUsageKeyboardP: case UIKeyboardHIDUsageKeyboardEscape:        return MS_INPUT_PAUSE;
        default: return 0;
    }
}

/// 처리했으면 YES. 처리한 버튼은 시스템으로 넘기지 않는다(넘기면 ESC·메뉴에서 앱이 닫힌다).
- (BOOL)handle:(UIPress *)p down:(BOOL)down {
    if (p.key) {
        if (p.key.keyCode == UIKeyboardHIDUsageKeyboardM) { if (down) [self toggleSound]; return YES; }
        uint32_t bit = [self bitForKey:p.key.keyCode];
        if (!bit) return NO;
        [self press:bit down:down];
        return YES;
    }
    switch (p.type) {
        case UIPressTypeLeftArrow:  [self press:MS_INPUT_LEFT down:down];    return YES;
        case UIPressTypeRightArrow: [self press:MS_INPUT_RIGHT down:down];   return YES;
        case UIPressTypeUpArrow:    [self press:MS_INPUT_JUMP down:down];    return YES;
        case UIPressTypeDownArrow:  [self press:MS_INPUT_GRENADE down:down]; return YES;
        case UIPressTypeSelect:     [self press:MS_INPUT_FIRE down:down];    return YES;
        case UIPressTypePlayPause:
            // 짧게 누르면 일시정지, 길게 누르면 장갑차. 뗄 때 정한다.
            if (down) _playPauseAt = CACurrentMediaTime();
            else if (_playPauseAt > 0) {
                BOOL lng = CACurrentMediaTime() - _playPauseAt >= kLongPress && !self.gameState->paused;
                _latched |= lng ? MS_INPUT_SLUG_TOGGLE : MS_INPUT_PAUSE;
                _playPauseAt = 0;
            }
            return YES;
        case UIPressTypeMenu: {
            // 놀이 중에는 일시정지, 멈춘 상태에서는 앱을 나간다.
            ms_game_state_t *st = self.gameState;
            if (down) {
                _menuTaken = st && !st->paused && !st->game_over;
                if (_menuTaken) _latched |= MS_INPUT_PAUSE;
            } else if (!_menuTaken) {
                [self leaveApp];
            }
            return YES;
        }
        default: return NO;
    }
}

/// 홈으로 나간다. 게임패드 방식(controllerUserInteractionEnabled=NO)에서는 메뉴 버튼을 상위로 넘겨도
/// 시스템이 앱을 닫지 않아 직접 부른다. 공개 API 가 아니므로 TrollStore 설치용으로만 쓴다.
- (void)leaveApp {
    [self savePreferencesToDefaults];
    UIApplication *app = [UIApplication sharedApplication];
    SEL suspend = NSSelectorFromString(@"suspend");
    [MSLog info:MSLogCatApp fmt:@"메뉴 버튼으로 나가기 가능=%d", [app respondsToSelector:suspend]];
    if ([app respondsToSelector:suspend]) ((void (*)(id, SEL))[app methodForSelector:suspend])(app, suspend);
}

- (NSSet<UIPress *> *)unhandled:(NSSet<UIPress *> *)presses down:(BOOL)down {
    NSMutableSet *rest = [NSMutableSet set];
    for (UIPress *p in presses) if (![self handle:p down:down]) [rest addObject:p];
    return rest;
}

- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    NSSet *rest = [self unhandled:presses down:YES];
    if (rest.count) [super pressesBegan:rest withEvent:event];
}

- (void)pressesEnded:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    NSSet *rest = [self unhandled:presses down:NO];
    if (rest.count) [super pressesEnded:rest withEvent:event];
}

- (void)pressesCancelled:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    [self clearInput];
    [super pressesCancelled:presses withEvent:event];
}

#pragma mark - 레이어에 그리기

/// 세계 좌표를 화면 좌표로 바꾸는 배율
- (CGFloat)worldScale {
    return (self.bounds.size.height * kGroundScreenRatio) / MS_GROUND_Y;
}

- (CALayer *)nextLayer {
    if (_used == _pool.count) {
        CALayer *l = [CALayer layer];
        l.magnificationFilter = kCAFilterNearest;   // 도트는 보간하지 않는다
        [_stage addSublayer:l];
        [_pool addObject:l];
    }
    CALayer *l = _pool[_used++];
    l.hidden = NO;
    return l;
}

- (void)put:(CGImageRef)image sheet:(MSSpriteSheet *)sheet frame:(NSInteger)frame rect:(CGRect)r
       flip:(BOOL)flip angle:(CGFloat)angle alpha:(CGFloat)alpha {
    CALayer *l = [self nextLayer];
    if (l.contents != (__bridge id)image) l.contents = (__bridge id)image;
    CGFloat n = sheet.frameCount;
    frame = MAX(0, MIN(sheet.frameCount - 1, frame));
    l.contentsRect = CGRectMake(frame / n, 0, 1.0 / n, 1);
    l.backgroundColor = NULL;
    l.cornerRadius = 0;
    l.opacity = alpha;
    l.affineTransform = CGAffineTransformIdentity;
    l.bounds = CGRectMake(0, 0, r.size.width, r.size.height);
    l.position = CGPointMake(CGRectGetMidX(r), CGRectGetMidY(r));
    if (flip || angle != 0) l.affineTransform = CGAffineTransformScale(CGAffineTransformMakeRotation(angle), flip ? -1 : 1, 1);
}

- (void)put:(MSSpriteSheet *)sheet frame:(NSInteger)frame rect:(CGRect)r {
    if (sheet.valid) [self put:sheet.image sheet:sheet frame:frame rect:r flip:NO angle:0 alpha:1];
}

- (void)fill:(CGRect)r color:(UIColor *)c radius:(CGFloat)radius {
    CALayer *l = [self nextLayer];
    l.contents = nil;
    l.opacity = 1;
    l.affineTransform = CGAffineTransformIdentity;
    l.frame = r;
    l.cornerRadius = radius;
    l.backgroundColor = c.CGColor;
}

/// 발밑 중심을 기준으로 놓는다. 높이를 주면 가로는 비율대로 따라간다.
- (void)stand:(MSSpriteSheet *)sheet frame:(NSInteger)frame footX:(CGFloat)fx footY:(CGFloat)fy
       height:(CGFloat)h flip:(BOOL)flip flash:(BOOL)flash alpha:(CGFloat)alpha {
    CGFloat w = sheet.valid ? h * sheet.frameWidth / MAX(1.0, sheet.frameHeight) : h * 0.7;
    CGRect r = CGRectMake(fx - w * 0.5, fy - h, w, h);
    if (!sheet.valid) { [self fill:r color:[UIColor colorWithRed:0.84 green:0.22 blue:0.2 alpha:1] radius:0]; return; }
    [self put:sheet.image sheet:sheet frame:frame rect:r flip:flip angle:0 alpha:alpha];
    if (flash && sheet.flashImage) [self put:sheet.flashImage sheet:sheet frame:frame rect:r flip:flip angle:0 alpha:0.75];
}

/// 화면을 가로로 채우도록 그림을 이어 깐다
- (void)tile:(MSSpriteSheet *)sheet y:(CGFloat)y height:(CGFloat)h offset:(CGFloat)off {
    if (!sheet.valid) return;
    CGFloat w = h * sheet.frameWidth / MAX(1.0, sheet.frameHeight);
    for (CGFloat x = -fmod(off, w); x < self.bounds.size.width; x += w)
        [self put:sheet frame:0 rect:CGRectMake(x, y, w + 1, h)];
}

#pragma mark - 배경

- (void)drawBackground:(CGFloat)k camera:(CGFloat)camX {
    CGSize sz = self.bounds.size;
    CGFloat groundY = sz.height * kGroundScreenRatio;

    CGFloat sunR = sz.height * 0.13;
    CGFloat sunX = sz.width * 0.72 - camX * 0.06;
    [self fill:CGRectMake(sunX - sunR, groundY - sz.height * 0.26 - sunR * 1.3, sunR * 2, sunR * 2)
         color:[UIColor colorWithRed:1.0 green:0.80 blue:0.42 alpha:1.0] radius:sunR];

    [self tile:_shBGFar y:groundY - sz.height * 0.26 height:sz.height * 0.26 offset:camX * 0.25 * k];

    // 중경 소품 — 시차 0.6. 위치는 좌표 해시로 정하므로 매 프레임 같은 자리에 선다.
    if (_shBGMid.valid) {
        CGFloat spacing = 520.0, px = camX * 0.6;
        long first = (long)floor(px / spacing) - 1;
        for (long i = first; i < first + 6; i++) {
            uint32_t hash = (uint32_t)i * 2654435761u;
            CGFloat jitter = (CGFloat)((hash >> 8) % 160) - 80.0;
            CGFloat sx = ((CGFloat)i * spacing + jitter - px) * k;
            if (sx < -300 || sx > sz.width + 300) continue;
            [self stand:_shBGMid frame:(hash >> 4) % 6 footX:sx footY:groundY + 6
                 height:sz.height * 0.20 * (0.8 + (CGFloat)((hash >> 16) % 40) / 100.0)
                   flip:((hash >> 24) & 1) flash:NO alpha:1];
        }
    }

    CGFloat below = sz.height - groundY;
    [self fill:CGRectMake(0, groundY, sz.width, below) color:[UIColor colorWithRed:0.55 green:0.36 blue:0.16 alpha:1] radius:0];
    [self tile:_shGround y:groundY - 4 height:below + 4 offset:camX * k];
}

#pragma mark - 등장인물

- (void)drawPlayer:(ms_game_state_t *)st scale:(CGFloat)k {
    ms_player_t *p = &st->player;
    CGFloat fx = (p->x + p->w * 0.5 - st->camera_x) * k;
    CGFloat fy = p->y * k;
    BOOL flip = (p->facing < 0);
    // 무적 시간에는 깜빡인다
    CGFloat alpha = (!st->game_over && p->invuln_frames > 0 && (st->tick_count / 3) % 2 == 0) ? 0.45 : 1.0;

    if (p->in_slug) {
        [self stand:_shSlug frame:0 footX:fx footY:fy height:p->h * 1.15 * k flip:flip flash:NO alpha:alpha];
        return;
    }

    MSSpriteSheet *sheet = _shRun;
    NSInteger frame = 0;
    switch (p->anim_state) {
        case MS_ANIM_RUN:     sheet = _shRun;  frame = (p->anim_timer / 5) % 6; break;
        case MS_ANIM_JUMP:    sheet = _shJump; frame = 1; break;
        case MS_ANIM_FALL:    sheet = _shJump; frame = 2; break;
        case MS_ANIM_FIRE:    sheet = _shFire; frame = (p->muzzle_timer > 3) ? 0 : 1; break;
        case MS_ANIM_FIRE_UP: sheet = _shFire; frame = 2; break;
        case MS_ANIM_HIT:     sheet = _shHit;  frame = MIN(1, p->anim_timer / 6); break;
        case MS_ANIM_DEAD:    sheet = _shHit;  frame = MIN(3, 1 + p->anim_timer / 10); break;
        case MS_ANIM_IDLE:
        default:              sheet = _shFire; frame = 3; break;
    }
    [self stand:sheet frame:frame footX:fx footY:fy height:p->h * 1.12 * k flip:flip flash:NO alpha:alpha];
}

- (void)drawEnemies:(ms_game_state_t *)st scale:(CGFloat)k {
    for (int i = 0; i < MS_MAX_ENEMIES; ++i) {
        ms_enemy_t *en = &st->enemies[i];
        if (!en->active) continue;

        CGFloat fx = (en->x + 24.0 - st->camera_x) * k;
        CGFloat fy = en->y * k;
        if (fx < -320 || fx > self.bounds.size.width + 320) continue;

        BOOL dying = en->death_timer > 0;
        BOOL drawnFacingRight = YES;       // 병사 그림은 오른쪽, 차량 그림은 왼쪽을 본다
        MSSpriteSheet *sheet = _shEnemyRun;
        NSInteger frame = 0;
        CGFloat h = 66.0 * k, alpha = 1;

        switch (en->kind) {
            case MS_ENEMY_TANK:        sheet = _shTank; h = 86.0 * k; drawnFacingRight = NO; break;
            case MS_ENEMY_HELI:        sheet = _shHeli; frame = (st->tick_count / 3) % 2; h = 74.0 * k; drawnFacingRight = NO; break;
            case MS_ENEMY_BOSS_TANK:   sheet = _shBossTank;   h = 150.0 * k; drawnFacingRight = NO; break;
            case MS_ENEMY_BOSS_CANNON: sheet = _shBossCannon; h = 150.0 * k; drawnFacingRight = NO; break;
            case MS_ENEMY_BUNKER_GUARD: sheet = _shGrenadier; frame = (en->ai_timer < 12) ? 2 : (en->ai_timer < 26 ? 1 : 0); break;
            case MS_ENEMY_TOWER_GUARD:  sheet = _shEnemyAttack; frame = (en->ai_timer > 120) ? 1 : 0; break;
            case MS_ENEMY_PARATROOPER:
                if (en->vy > 0.0f) { sheet = _shPara; h = 100.0 * k; }
                else frame = (en->anim_timer / 6) % 4;
                break;
            default: frame = (en->anim_timer / 6) % 4; break;
        }
        BOOL vehicle = !drawnFacingRight;
        if (dying && vehicle) {
            // 차량은 깜빡이며 사라지고 폭발이 덮는다
            if ((en->death_timer / 4) % 2 == 0) continue;
            alpha = 0.8;
        } else if (dying) {
            sheet = _shEnemyDeath; frame = MIN(3, en->anim_timer / 6);
        }

        // 벙커·망루는 구조물을 먼저 깔고 그 위에 병사를 놓는다. 병사가 쓰러져도 남아 있게 한다.
        if (en->kind == MS_ENEMY_BUNKER_GUARD) {
            [self stand:_shBunker frame:0 footX:fx footY:MS_GROUND_Y * k height:(MS_GROUND_Y - en->y + 8) * k
                   flip:NO flash:NO alpha:1];
        } else if (en->kind == MS_ENEMY_TOWER_GUARD) {
            CGFloat post = 9.0 * k, top = fy;
            UIColor *wood = [UIColor colorWithRed:0.42 green:0.27 blue:0.14 alpha:1];
            UIColor *lit = [UIColor colorWithRed:0.62 green:0.43 blue:0.24 alpha:1];
            for (int side = -1; side <= 1; side += 2)
                [self fill:CGRectMake(fx + side * 26 * k - post / 2, top, post, (MS_GROUND_Y - en->y) * k) color:wood radius:0];
            for (CGFloat y = top + 34 * k; y < MS_GROUND_Y * k - 10 * k; y += 38 * k)
                [self fill:CGRectMake(fx - 26 * k, y, 52 * k, 5 * k) color:wood radius:0];
            [self fill:CGRectMake(fx - 40 * k, top, 80 * k, 8 * k) color:lit radius:0];
        }

        [self stand:sheet frame:frame footX:fx footY:fy height:h
               flip:(en->facing > 0) != drawnFacingRight flash:en->hit_flash > 2 alpha:alpha];
    }
}

- (void)drawItems:(ms_game_state_t *)st scale:(CGFloat)k {
    for (int i = 0; i < MS_MAX_HOSTAGES; ++i) {
        ms_hostage_t *h = &st->hostages[i];
        if (!h->active) continue;
        NSInteger frame = h->rescued == 0 ? 0 : (h->rescued <= 60 ? 1 : 2);
        CGFloat bob = (frame == 2 && (h->rescued / 6) % 2) ? 4 * k : 0;
        [self stand:_shHostage frame:frame footX:(h->x - st->camera_x) * k footY:MS_GROUND_Y * k - bob
             height:66 * k flip:frame == 2 flash:NO alpha:1];
    }
    for (int i = 0; i < MS_MAX_ITEMS; ++i) {
        ms_item_t *it = &st->items[i];
        if (!it->active) continue;
        CGFloat bob = sinf(it->timer * 0.1f) * 3 * k;
        [self stand:_shItems frame:it->kind footX:(it->x - st->camera_x) * k footY:it->y * k - 4 * k + bob
             height:44 * k flip:NO flash:NO alpha:1];
    }
}

#pragma mark - 탄환·이펙트

- (void)drawBullets:(ms_game_state_t *)st scale:(CGFloat)k {
    if (!_shBullets.valid) return;
    for (int i = 0; i < MS_MAX_BULLETS; ++i) {
        ms_bullet_t *b = &st->bullets[i];
        if (!b->active) continue;
        NSInteger frame = b->is_grenade ? 2 : (b->is_rocket ? 3 : (b->from_player ? 0 : 1));
        CGFloat h = (b->is_grenade ? 26.0 : (b->is_rocket ? 34.0 : 22.0)) * k;
        CGFloat w = h * _shBullets.frameWidth / MAX(1.0, _shBullets.frameHeight);
        // 탄 그림은 오른쪽 위 45도를 보고 있다. 그만큼 더 돌려야 날아가는 쪽을 향한다.
        CGFloat angle = b->is_grenade ? b->ttl_frames * -0.25 : atan2f(b->vy, b->vx) + M_PI_4;
        [self put:_shBullets.image sheet:_shBullets frame:frame
             rect:CGRectMake((b->x - st->camera_x) * k - w / 2, b->y * k - h / 2, w, h)
             flip:NO angle:angle alpha:1];
    }
}

- (void)drawEffects:(ms_game_state_t *)st scale:(CGFloat)k {
    for (int i = 0; i < MS_MAX_EFFECTS; ++i) {
        ms_effect_t *fx = &st->effects[i];
        if (!fx->active) continue;
        MSSpriteSheet *sheet = nil;
        CGFloat base = 60.0;
        switch (fx->kind) {
            case MS_FX_EXPLOSION: sheet = _shExplosion; base = 96.0; break;
            case MS_FX_IMPACT:    sheet = _shImpact;    base = 44.0; break;
            case MS_FX_SMOKE:     sheet = _shSmoke;     base = 40.0; break;
            case MS_FX_MUZZLE:    sheet = _shMuzzle;    base = 42.0; break;
            default: break;
        }
        CGFloat h = base * fx->scale * k, w = h * sheet.frameWidth / MAX(1.0, sheet.frameHeight);
        [self put:sheet frame:fx->frame
             rect:CGRectMake((fx->x - st->camera_x) * k - w / 2, fx->y * k - h / 2, w, h)];
    }
    for (int i = 0; i < MS_MAX_PARTICLES; ++i) {   // 불똥
        ms_particle_t *pt = &st->particles[i];
        if (!pt->active) continue;
        uint32_t c = pt->color_argb;
        UIColor *color = [UIColor colorWithRed:((c >> 16) & 255) / 255.0 green:((c >> 8) & 255) / 255.0
                                          blue:(c & 255) / 255.0 alpha:MIN(1.0, pt->life / 12.0)];
        [self fill:CGRectMake((pt->x - st->camera_x) * k, pt->y * k, 5 * k, 5 * k) color:color radius:0];
    }
}

#pragma mark - HUD

- (CGFloat)number:(int)value x:(CGFloat)x y:(CGFloat)y height:(CGFloat)h alignRight:(BOOL)right {
    if (!_shDigits.valid) return x;
    char buf[16];
    int n = snprintf(buf, sizeof(buf), "%d", MAX(0, value));
    CGFloat dw = h * _shDigits.frameWidth / MAX(1.0, _shDigits.frameHeight);
    if (right) x -= dw * n;
    for (int i = 0; i < n; i++, x += dw) [self put:_shDigits frame:buf[i] - '0' rect:CGRectMake(x, y, dw, h)];
    return x;
}

- (CGFloat)icon:(MSSpriteSheet *)sheet frame:(NSInteger)frame value:(int)value x:(CGFloat)x y:(CGFloat)y height:(CGFloat)h {
    CGFloat w = h * sheet.frameWidth / MAX(1.0, sheet.frameHeight);
    [self put:sheet frame:frame rect:CGRectMake(x, y, w, h)];
    return [self number:value x:x + w + 8 y:y height:h alignRight:NO] + h * 0.8;
}

- (void)drawHUD:(ms_game_state_t *)st {
    CGSize sz = self.bounds.size;
    CGFloat ui = MAX(1.0, sz.height / 1080.0) * st->switches.ui_scale_percent / 150.0;
    CGFloat h = 50.0 * ui, y = 34.0 * ui;
    CGFloat left = MAX(80.0, self.safeAreaInsets.left), right = sz.width - MAX(80.0, self.safeAreaInsets.right);

    // 반투명 띠 — 밝은 하늘 위에서도 숫자가 읽히도록
    [self fill:CGRectMake(0, 0, sz.width, h + y * 1.6) color:[UIColor colorWithWhite:0 alpha:0.42] radius:0];

    CGFloat x = [self icon:_shIcons frame:0 value:st->player.hp x:left y:y height:h];
    x = [self icon:_shIcons frame:1 value:st->player.grenade_count x:x y:y height:h];
    if (st->player.in_slug)
        x = [self icon:_shIcons frame:4 value:st->player.slug_hp x:x y:y height:h];
    else if (st->player.weapon != MS_WEAPON_RIFLE)
        x = [self icon:_shItems frame:st->player.weapon == MS_WEAPON_ROCKET ? MS_ITEM_ROCKET : MS_ITEM_MACHINEGUN
                 value:st->player.ammo x:x y:y height:h];
    if (st->rescued_count > 0) [self icon:_shHostage frame:1 value:st->rescued_count x:x y:y height:h];
    [self number:st->score x:right y:y height:h alignRight:YES];

    for (int i = 0; st->boss_fight && i < MS_MAX_ENEMIES; ++i) {   // 보스 체력
        ms_enemy_t *en = &st->enemies[i];
        if (!en->active || en->kind < MS_ENEMY_BOSS_TANK) continue;
        CGFloat w = sz.width * 0.4, bx = (sz.width - w) / 2, by = h + y * 1.6 + 18;
        [self fill:CGRectMake(bx - 4, by - 4, w + 8, 26) color:[UIColor colorWithWhite:0 alpha:0.7] radius:4];
        [self fill:CGRectMake(bx, by, w * MAX(0, en->hp) / MAX(1, en->max_hp), 18)
             color:[UIColor colorWithRed:0.93 green:0.25 blue:0.16 alpha:1] radius:2];
    }
}

- (void)updateMessage:(ms_game_state_t *)st {
    NSString *title = nil, *sub = @"";
    if (st->game_over) {
        title = @"GAME OVER";
        sub = [NSString stringWithFormat:@"점수 %d · 최고 %d\n%@", st->score, st->best_score,
               st->state_timer >= MS_RETRY_DELAY ? @"발사 버튼을 누르면 다시 시작합니다" : @""];
    } else if (st->paused) {
        title = @"PAUSED";
        sub = @"재생/일시정지 버튼을 누르면 이어서 합니다\n메뉴 버튼을 누르면 나갑니다";
    } else if (st->stage_clear) {
        title = [NSString stringWithFormat:@"MISSION %d COMPLETE", st->stage_index];
        sub = [NSString stringWithFormat:@"구한 포로 %d명 · 점수 %d", st->rescued_count, st->score];
    } else if (st->tick_count < 150) {
        title = [NSString stringWithFormat:@"MISSION %d", st->stage_index];
        if (st->stage_index == 1) sub = @"리모컨: 좌우 이동 · 위 점프 · 가운데 발사 · 아래 수류탄\n재생/일시정지를 길게 누르면 장갑차";
    }
    BOOL show = title != nil;
    if (_title.hidden == show) _title.hidden = _subtitle.hidden = !show;
    if (show && ![_title.text isEqualToString:title]) _title.text = title;
    if (show && ![_subtitle.text isEqualToString:sub]) _subtitle.text = sub;
}

#pragma mark - 프레임

- (void)renderFrame {
    ms_game_state_t *st = self.gameState;
    if (!st || !st->initialized || self.bounds.size.height <= 0) return;
    [self loadSheetsIfNeeded];
    CGFloat k = [self worldScale];

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _used = 0;
    [self drawBackground:k camera:st->camera_x];
    [self drawEnemies:st scale:k];
    [self drawItems:st scale:k];
    [self drawPlayer:st scale:k];
    [self drawBullets:st scale:k];
    [self drawEffects:st scale:k];
    [self drawHUD:st];
    for (NSUInteger i = _used; i < _pool.count && !_pool[i].hidden; i++) _pool[i].hidden = YES;
    [self updateMessage:st];
    [CATransaction commit];
}

@end
