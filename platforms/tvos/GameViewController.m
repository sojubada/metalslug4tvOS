#import "GameViewController.h"
#import "TVOSGameBridge.h"
#import "MSSprite.h"
#import "MSAudio.h"
#import "MSLog.h"
#import <QuartzCore/QuartzCore.h>

@interface GameViewController ()
@property (strong, nonatomic) TVOSGameView *gameView;
@property (strong, nonatomic) CADisplayLink *displayLink;
@property (assign, nonatomic) ms_game_state_t gameState;
@property (assign, nonatomic) CFTimeInterval lastTimestamp;
@property (assign, nonatomic) double pending;      // 아직 게임에 반영하지 않은 시간(초)
@property (assign, nonatomic) int statFrames;      // 프레임 수 기록용
@property (assign, nonatomic) int statTicks;
@property (assign, nonatomic) CFTimeInterval statSince;
@end

@implementation GameViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    [MSLog start];
    [MSLog info:MSLogCatApp fmt:@"게임 시작 v%@ (%@) %@ tvOS %@ 로그 %@",
          [NSBundle mainBundle].infoDictionary[@"CFBundleShortVersionString"],
          [NSBundle mainBundle].infoDictionary[@"CFBundleVersion"],
          [UIDevice currentDevice].model, [UIDevice currentDevice].systemVersion, MSLog.logPath];
    [[MSSpriteStore shared] preloadAndAudit];
    [[MSAudio shared] start];

    ms_switches_t sw = {
        .safe_mode_fallback   = false,
        .high_contrast_hud    = true,
        .sound_enabled        = true,
        .ui_scale_percent     = 150,
        .hi_res_upscale       = true,
        .render_scale_percent = 200,
        .remaster_tier        = 2
    };
    ms_game_init(&_gameState, 1, 0, sw);

    self.gameView = [[TVOSGameView alloc] initWithFrame:self.view.bounds];
    self.gameView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    self.gameView.gameState = &_gameState;
    [self.gameView loadPreferencesFromDefaults];
    [self.view addSubview:self.gameView];

    [MSLog info:MSLogCatGame fmt:@"스테이지 %d 시작 hp=%d 수류탄=%d 지면=%.0f 세계폭=%.0f",
          _gameState.stage_index, _gameState.player.hp, _gameState.player.grenade_count,
          (double)MS_GROUND_Y, (double)MS_WORLD_WIDTH];

    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    [nc addObserver:self selector:@selector(onResignActive) name:UIApplicationWillResignActiveNotification object:nil];
    [nc addObserver:self selector:@selector(updateControllerMode) name:GCControllerDidConnectNotification object:nil];
    [nc addObserver:self selector:@selector(updateControllerMode) name:GCControllerDidDisconnectNotification object:nil];
    self.controllerUserInteractionEnabled = YES;
    [self updateControllerMode];

    self.displayLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(onFrame:)];
    [self.displayLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
}

- (NSArray<id<UIFocusEnvironment>> *)preferredFocusEnvironments {
    return self.gameView ? @[self.gameView] : @[];
}

/// 게임패드가 붙어 있으면 버튼을 시스템이 해석하지 않게 한다. 그대로 두면 B 는 앱 종료,
/// X 는 일시정지, A 는 선택(발사)으로도 들어온다. 리모컨만 있을 때는 시스템 입력을 쓴다.
- (void)updateControllerMode {
    BOOL gamepad = NO;
    for (GCController *c in [GCController controllers]) if (c.extendedGamepad) gamepad = YES;
    if (self.controllerUserInteractionEnabled != !gamepad) {
        self.controllerUserInteractionEnabled = !gamepad;
        [MSLog info:MSLogCatInput fmt:@"입력 방식 %@", gamepad ? @"게임패드" : @"리모컨·키보드"];
    }
}

/// 앱이 가려지면 멈춘다. 돌아왔을 때 이미 맞고 있거나 버튼이 눌린 채 남지 않게 한다.
- (void)onResignActive {
    [self.gameView clearInput];
    if (!_gameState.game_over && !_gameState.stage_clear) _gameState.paused = true;
    [[MSAudio shared] setMusic:nil];
}

- (void)onFrame:(CADisplayLink *)link {
    CFTimeInterval now = link.timestamp;
    double dt = (self.lastTimestamp > 0.0) ? now - self.lastTimestamp : MS_TICK_SEC;
    self.lastTimestamp = now;

    // 게임은 늘 1/60초씩 나아간다. 화면이 느려도 게임 속도는 그대로이고, 길게 멈췄을 때만 건너뛴다.
    self.pending = MIN(self.pending + dt, 0.1);
    int ticks = (int)(self.pending * 60.0 + 0.01);
    if (ticks > 0) {
        self.pending = MAX(0.0, self.pending - ticks / 60.0);
        uint32_t mask = [self.gameView pollCombinedInputMask];
        BOOL wasOver = _gameState.game_over, wasClear = _gameState.stage_clear;
        uint32_t sfx = 0;
        for (int i = 0; i < ticks; i++) {
            ms_game_step(&_gameState, mask, MS_TICK_SEC);
            sfx |= _gameState.sfx_events;
        }
        [[MSAudio shared] playEvents:sfx enabled:_gameState.switches.sound_enabled];

        if (!wasOver && _gameState.game_over) {
            [MSLog info:MSLogCatGame fmt:@"게임 오버 stage=%d x=%.0f score=%d best=%d tick=%u", _gameState.stage_index,
                  _gameState.player.x, _gameState.score, _gameState.best_score, _gameState.tick_count];
            [self saveGamePreferences];
        }
        if (!wasClear && _gameState.stage_clear) {
            [MSLog info:MSLogCatGame fmt:@"스테이지 클리어 stage=%d hp=%d 포로=%d score=%d tick=%u", _gameState.stage_index,
                  _gameState.player.hp, _gameState.rescued_count, _gameState.score, _gameState.tick_count];
            [self saveGamePreferences];
        }
    }
    BOOL quiet = !_gameState.switches.sound_enabled || _gameState.paused || _gameState.game_over || _gameState.stage_clear;
    [[MSAudio shared] setMusic:quiet ? nil : (_gameState.boss_fight ? @"bgm_boss" : @"bgm_stage")];

    [self.gameView renderFrame];

    self.statFrames++;
    self.statTicks += ticks;
    if (self.statSince <= 0) { self.statSince = now; self.statFrames = self.statTicks = 0; }
    else if (now - self.statSince >= 10.0) {
        [MSLog info:MSLogCatRender fmt:@"최근 %.0f초 화면 %.1f fps 게임 %.1f 틱/초 x=%.0f", now - self.statSince,
              self.statFrames / (now - self.statSince), self.statTicks / (now - self.statSince), _gameState.player.x];
        self.statSince = now; self.statFrames = self.statTicks = 0;
    }
}

- (void)saveGamePreferences { [self.gameView savePreferencesToDefaults]; }

- (void)handleMemoryWarning {
    [MSLog warn:MSLogCatApp fmt:@"메모리 경고 — 안전 모드로 내린다 (현재 %zuMB 추정)",
          _gameState.approx_mem_bytes / (1024 * 1024)];
    _gameState.switches.safe_mode_fallback = true;
    _gameState.switches.hi_res_upscale = false;
    ms_recalc_resolution(&_gameState);
}

- (void)dealloc {
    [self.displayLink invalidate];
    ms_release_stage_assets(&_gameState);
}

@end
