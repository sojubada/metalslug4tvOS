//  MSSprite — 스프라이트 아틀라스 적재와 그리기
//
//  assets/ 에 들어 있는 아틀라스(프레임을 가로로 이어 붙인 PNG)를 한 번만
//  읽어 둔다. 그리는 쪽은 한 장을 올려 두고 프레임 칸만 바꿔 보여 준다.

#import <UIKit/UIKit.h>

@interface MSSpriteSheet : NSObject
@property (nonatomic, readonly) CGImageRef image;
/// 피격 섬광용. 같은 모양을 흰색으로 채운 그림. 처음 쓸 때 한 번 만든다.
@property (nonatomic, readonly) CGImageRef flashImage;
@property (nonatomic, readonly) NSInteger frameCount;
@property (nonatomic, readonly) CGFloat frameWidth;
@property (nonatomic, readonly) CGFloat frameHeight;
/// 적재에 실패했으면 NO. 이 경우 렌더러는 단색 대체 도형을 그린다.
@property (nonatomic, readonly) BOOL valid;
@end

@interface MSSpriteStore : NSObject

+ (instancetype)shared;

/// 번들의 assets/<상대경로>.png 를 읽는다. 예: @"Character/Player/Run"
/// 같은 경로를 다시 부르면 캐시에서 돌려준다.
- (MSSpriteSheet *)sheet:(NSString *)relativePath frames:(NSInteger)frames;

/// 앱 시작 시 한 번 호출해 어떤 파일이 있고 없는지 로그로 남긴다.
- (void)preloadAndAudit;

@end
