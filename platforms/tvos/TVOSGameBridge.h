#import <UIKit/UIKit.h>
#import <GameController/GameController.h>
#include "ms_game.h"

/// 게임 화면. 스프라이트 하나를 레이어 하나로 올려 GPU 가 합성하게 한다.
@interface TVOSGameView : UIView
@property (nonatomic, assign) ms_game_state_t *gameState;
@property (nonatomic, assign) uint32_t activeInputMask;
- (void)loadPreferencesFromDefaults;
- (void)savePreferencesToDefaults;
/// 지금 눌린 버튼들. 두 프레임 사이에 눌렀다 뗀 버튼도 한 번은 들어간다.
- (uint32_t)pollCombinedInputMask;
/// 앱이 뒤로 갈 때 부른다. 눌린 채로 남는 버튼을 없앤다.
- (void)clearInput;
/// 게임 상태를 화면에 옮긴다. 프레임마다 한 번 부른다.
- (void)renderFrame;
@end
