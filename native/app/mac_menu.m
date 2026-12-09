/*
 * haku-based-mac macOS 桌面前端原生菜单栏与待机默认封面视图实现（基于 AppKit）
 */
#import "native/app/mac_menu.h"
#import "native/app/app.h"
#import "native/app/mac_cheats.h"

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <string.h>

@interface HakuBasedMacMenuTarget : NSObject
@property(nonatomic, assign) NcMacMenuAction pendingAction;
@property(nonatomic, copy) NSString *pendingPath;
@property(nonatomic, copy) NSString *dataDir;

@property(nonatomic, strong) NSMenuItem *pauseItem;
@property(nonatomic, strong) NSMenuItem *muteItem;
@property(nonatomic, strong) NSMenuItem *quickSaveItem;
@property(nonatomic, strong) NSMenuItem *quickLoadItem;
@property(nonatomic, strong) NSMenuItem *restartItem;
@property(nonatomic, strong) NSMenuItem *aspectAutoItem;
@property(nonatomic, strong) NSMenuItem *aspect43Item;
@property(nonatomic, strong) NSMenuItem *aspect169Item;
@property(nonatomic, strong) NSMenuItem *aspectStretchItem;
@property(nonatomic, strong) NSMenuItem *fxaaItem;
@property(nonatomic, strong) NSMenuItem *upscaleBilinearItem;
@property(nonatomic, strong) NSMenuItem *upscaleSgsrItem;
@property(nonatomic, strong) NSMenuItem *fullscreenItem;
@property(nonatomic, strong) NSMenuItem *cheatsItem;

- (void)onAction:(NSMenuItem *)sender;
- (void)onShowShortcuts:(id)sender;
- (void)onOpenCheats:(id)sender;
- (void)onImportCheat:(id)sender;
- (void)onOpenCheatsFolder:(id)sender;
@end

static HakuBasedMacMenuTarget *g_target;

/* 金手指管理面板（定义见文件后部） */
static void cheats_panel_show(void);
static void cheats_panel_reload(void);
static void cheats_import_dialog(void);

static bool run_open_panel(NSString *title, NSString *extsCsv, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return false;
    }
    out[0] = 0;
    @autoreleasepool {
        [NSApp activateIgnoringOtherApps:YES];
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        [panel setTitle:title ?: @"选择文件"];
        [panel setCanChooseFiles:YES];
        [panel setCanChooseDirectories:NO];
        [panel setAllowsMultipleSelection:NO];

        if (extsCsv && extsCsv.length > 0) {
            NSMutableArray<UTType *> *types = [NSMutableArray array];
            for (NSString *ext in [extsCsv componentsSeparatedByString:@","]) {
                NSString *trimmed = [ext stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
                if (trimmed.length > 0) {
                    UTType *t = [UTType typeWithFilenameExtension:trimmed];
                    if (t) {
                        [types addObject:t];
                    }
                }
            }
            if (types.count > 0) {
                [panel setAllowedContentTypes:types];
            }
        }

        if ([panel runModal] == NSModalResponseOK) {
            NSURL *url = [[panel URLs] firstObject];
            if (url && [url isFileURL]) {
                const char *utf8 = [[url path] UTF8String];
                if (utf8) {
                    snprintf(out, cap, "%s", utf8);
                    return true;
                }
            }
        }
        return false;
    }
}

@implementation HakuBasedMacMenuTarget

- (void)onAction:(NSMenuItem *)sender
{
    NcMacMenuAction act = (NcMacMenuAction)[sender tag];
    if (act == NC_MENU_OPEN_ISO) {
        char path[2048];
        if (run_open_panel(@"选择 Xbox 游戏镜像 (.iso / .xiso)", @"iso,xiso", path, sizeof(path))) {
            self.pendingPath = [NSString stringWithUTF8String:path];
            self.pendingAction = act;
        }
        return;
    }
    if (act == NC_MENU_OPEN_STATE) {
        char path[2048];
        if (run_open_panel(@"选择 haku-based-mac 存档文件 (.hxs)", @"hxs", path, sizeof(path))) {
            self.pendingPath = [NSString stringWithUTF8String:path];
            self.pendingAction = act;
        }
        return;
    }
    self.pendingPath = nil;
    self.pendingAction = act;
}

- (void)onOpenDataFolder:(id)sender
{
    (void)sender;
    if (self.dataDir && self.dataDir.length > 0) {
        NSURL *url = [NSURL fileURLWithPath:self.dataDir isDirectory:YES];
        [[NSWorkspace sharedWorkspace] openURL:url];
    }
}

- (void)onAbout:(id)sender
{
    (void)sender;
    @autoreleasepool {
        NSAlert *alert = [[NSAlert alloc] init];
        [alert setAlertStyle:NSAlertStyleInformational];
        [alert setMessageText:@"haku-based-mac for macOS (Apple Silicon)"];
        [alert setInformativeText:
            @"初代 Xbox 原生模拟器 macOS 移植版（基于 hakuX 核心）：\n"
            @"• FEXCore x86-32 JIT + 16 KiB 宿主页虚拟内存适配\n"
            @"• NV2A HLE Vulkan + MoltenVK (Metal) 后端\n"
            @"• MCPX APU AudioQueue 音频 + CoreVideo 硬件 VSync"];
        [alert addButtonWithTitle:@"好"];
        [alert runModal];
    }
}

- (void)onOpenCheats:(id)sender
{
    (void)sender;
    cheats_panel_show();
}

- (void)onImportCheat:(id)sender
{
    (void)sender;
    cheats_import_dialog();
}

- (void)onOpenCheatsFolder:(id)sender
{
    (void)sender;
    NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:nc_mac_cheats_user_dir()] isDirectory:YES];
    [[NSWorkspace sharedWorkspace] openURL:url];
}

- (void)onShowShortcuts:(id)sender
{
    (void)sender;
    @autoreleasepool {
        NSAlert *alert = [[NSAlert alloc] init];
        [alert setAlertStyle:NSAlertStyleInformational];
        [alert setMessageText:@"键盘映射与快捷键说明"];
        [alert setInformativeText:
            @"【Player 1 键盘映射】\n"
            @"• WASD：左摇杆\n"
            @"• 方向键：十字键 (D-Pad)\n"
            @"• J / K / U / I（或 Z / X / C / V）：A / B / X / Y\n"
            @"• N / O（或 G / H）：White / Black\n"
            @"• Q / E：左扳机 LT / 右扳机 RT\n"
            @"• Enter / Space：Start    Backspace / Tab：Back\n"
            @"• 1 / 2：LThumb / RThumb\n\n"
            @"【模拟器快捷键】\n"
            @"• F1 或 Cmd+P：暂停 / 继续\n"
            @"• F2 或 Cmd+M：静音开关\n"
            @"• F5 或 Cmd+S：快速存档\n"
            @"• Cmd+L：加载快速存档\n"
            @"• Cmd+K：打开金手指管理器\n"
            @"• F6：切换显示比例   F7：FXAA 开关   F8：Bilinear / SGSR\n"
            @"• F11 或 Cmd+F：全屏切换\n"
            @"• Esc 或 Cmd+Q：退出"];
        [alert addButtonWithTitle:@"好"];
        [alert runModal];
    }
}

@end

static NSMenuItem *make_item(NSString *title, SEL sel, id target, NSString *key, NSInteger tag)
{
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:sel keyEquivalent:key ?: @""];
    [item setTarget:target];
    [item setTag:tag];
    return item;
}

void nc_mac_menu_init(const NcMacMenuState *st)
{
    @autoreleasepool {
        if (!g_target) {
            g_target = [[HakuBasedMacMenuTarget alloc] init];
        }
        g_target.dataDir = (st && st->data_dir) ? [NSString stringWithUTF8String:st->data_dir] : nil;

        NSMenu *mainMenu = [[NSMenu alloc] init];

        /* 1. 应用菜单 (haku-based-mac) */
        NSMenuItem *appRoot = [[NSMenuItem alloc] init];
        NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"haku-based-mac"];
        [appMenu addItem:make_item(@"关于 haku-based-mac...", @selector(onAbout:), g_target, @"", 0)];
        [appMenu addItem:[NSMenuItem separatorItem]];
        [appMenu addItem:make_item(@"隐藏 haku-based-mac", @selector(hide:), NSApp, @"h", 0)];
        [appMenu addItem:[NSMenuItem separatorItem]];
        [appMenu addItem:make_item(@"退出 haku-based-mac", @selector(onAction:), g_target, @"q", NC_MENU_QUIT)];
        [appRoot setSubmenu:appMenu];
        [mainMenu addItem:appRoot];

        /* 2. 文件菜单 */
        NSMenuItem *fileRoot = [[NSMenuItem alloc] init];
        NSMenu *fileMenu = [[NSMenu alloc] initWithTitle:@"文件"];
        [fileMenu addItem:make_item(@"打开游戏镜像...", @selector(onAction:), g_target, @"o", NC_MENU_OPEN_ISO)];
        [fileMenu addItem:make_item(@"从文件加载存档...", @selector(onAction:), g_target, @"", NC_MENU_OPEN_STATE)];
        [fileMenu addItem:[NSMenuItem separatorItem]];
        g_target.quickSaveItem = make_item(@"快速存档 (F5)", @selector(onAction:), g_target, @"s", NC_MENU_QUICKSAVE);
        [fileMenu addItem:g_target.quickSaveItem];
        g_target.quickLoadItem = make_item(@"加载快速存档", @selector(onAction:), g_target, @"l", NC_MENU_QUICKLOAD);
        [fileMenu addItem:g_target.quickLoadItem];
        [fileMenu addItem:[NSMenuItem separatorItem]];
        g_target.restartItem = make_item(@"重新启动当前镜像", @selector(onAction:), g_target, @"r", NC_MENU_RESTART);
        [fileMenu addItem:g_target.restartItem];
        [fileMenu addItem:make_item(@"启动 Xbox Dashboard", @selector(onAction:), g_target, @"", NC_MENU_DASHBOARD)];
        [fileMenu addItem:[NSMenuItem separatorItem]];
        [fileMenu addItem:make_item(@"在 Finder 中打开数据目录", @selector(onOpenDataFolder:), g_target, @"", 0)];
        [fileRoot setSubmenu:fileMenu];
        [mainMenu addItem:fileRoot];

        /* 3. 模拟控制菜单 */
        NSMenuItem *emuRoot = [[NSMenuItem alloc] init];
        NSMenu *emuMenu = [[NSMenu alloc] initWithTitle:@"模拟"];
        g_target.pauseItem = make_item(@"暂停模拟 (F1)", @selector(onAction:), g_target, @"p", NC_MENU_TOGGLE_PAUSE);
        g_target.muteItem = make_item(@"静音 (F2)", @selector(onAction:), g_target, @"m", NC_MENU_TOGGLE_MUTE);
        [emuMenu addItem:g_target.pauseItem];
        [emuMenu addItem:g_target.muteItem];
        [emuRoot setSubmenu:emuMenu];
        [mainMenu addItem:emuRoot];

        /* 3.5 金手指菜单 */
        NSMenuItem *chRoot = [[NSMenuItem alloc] init];
        NSMenu *chMenu = [[NSMenu alloc] initWithTitle:@"金手指"];
        g_target.cheatsItem = make_item(@"金手指管理器...", @selector(onOpenCheats:), g_target, @"k", 0);
        [chMenu addItem:g_target.cheatsItem];
        [chMenu addItem:make_item(@"导入金手指文件 (.etm / .xbtf)...", @selector(onImportCheat:), g_target, @"", 0)];
        [chMenu addItem:[NSMenuItem separatorItem]];
        [chMenu addItem:make_item(@"在 Finder 中打开金手指目录", @selector(onOpenCheatsFolder:), g_target, @"", 0)];
        [chRoot setSubmenu:chMenu];
        [mainMenu addItem:chRoot];

        /* 4. 画面菜单 */
        NSMenuItem *vidRoot = [[NSMenuItem alloc] init];
        NSMenu *vidMenu = [[NSMenu alloc] initWithTitle:@"画面"];

        NSMenuItem *aspectRoot = [[NSMenuItem alloc] initWithTitle:@"显示比例 (F6)" action:nil keyEquivalent:@""];
        NSMenu *aspectMenu = [[NSMenu alloc] initWithTitle:@"显示比例"];
        g_target.aspectAutoItem = make_item(@"自动 (Auto)", @selector(onAction:), g_target, @"", NC_MENU_ASPECT_AUTO);
        g_target.aspect43Item = make_item(@"4:3", @selector(onAction:), g_target, @"", NC_MENU_ASPECT_4_3);
        g_target.aspect169Item = make_item(@"16:9", @selector(onAction:), g_target, @"", NC_MENU_ASPECT_16_9);
        g_target.aspectStretchItem = make_item(@"拉伸填充 (Stretch)", @selector(onAction:), g_target, @"", NC_MENU_ASPECT_STRETCH);
        [aspectMenu addItem:g_target.aspectAutoItem];
        [aspectMenu addItem:g_target.aspect43Item];
        [aspectMenu addItem:g_target.aspect169Item];
        [aspectMenu addItem:g_target.aspectStretchItem];
        [aspectRoot setSubmenu:aspectMenu];
        [vidMenu addItem:aspectRoot];

        g_target.fxaaItem = make_item(@"FXAA 抗锯齿 (F7)", @selector(onAction:), g_target, @"", NC_MENU_TOGGLE_FXAA);
        [vidMenu addItem:g_target.fxaaItem];

        NSMenuItem *upscaleRoot = [[NSMenuItem alloc] initWithTitle:@"上采样算法 (F8)" action:nil keyEquivalent:@""];
        NSMenu *upscaleMenu = [[NSMenu alloc] initWithTitle:@"上采样算法"];
        g_target.upscaleBilinearItem = make_item(@"双线性 (Bilinear)", @selector(onAction:), g_target, @"", NC_MENU_UPSCALE_BILINEAR);
        g_target.upscaleSgsrItem = make_item(@"SGSR 超分 (Snapdragon GSR)", @selector(onAction:), g_target, @"", NC_MENU_UPSCALE_SGSR);
        [upscaleMenu addItem:g_target.upscaleBilinearItem];
        [upscaleMenu addItem:g_target.upscaleSgsrItem];
        [upscaleRoot setSubmenu:upscaleMenu];
        [vidMenu addItem:upscaleRoot];

        [vidMenu addItem:[NSMenuItem separatorItem]];
        g_target.fullscreenItem = make_item(@"全屏显示 (F11)", @selector(onAction:), g_target, @"f", NC_MENU_TOGGLE_FULLSCREEN);
        [vidMenu addItem:g_target.fullscreenItem];
        [vidRoot setSubmenu:vidMenu];
        [mainMenu addItem:vidRoot];

        /* 5. 帮助菜单 */
        NSMenuItem *helpRoot = [[NSMenuItem alloc] init];
        NSMenu *helpMenu = [[NSMenu alloc] initWithTitle:@"帮助"];
        [helpMenu addItem:make_item(@"键盘映射与快捷键说明...", @selector(onShowShortcuts:), g_target, @"", 0)];
        [helpRoot setSubmenu:helpMenu];
        [mainMenu addItem:helpRoot];

        [NSApp setMainMenu:mainMenu];
        nc_mac_menu_sync(st);
    }
}

void nc_mac_menu_sync(const NcMacMenuState *st)
{
    if (!g_target || !st) {
        return;
    }
    @autoreleasepool {
        [g_target.pauseItem setState:st->paused ? NSControlStateValueOn : NSControlStateValueOff];
        [g_target.pauseItem setEnabled:st->has_game];
        [g_target.muteItem setState:st->muted ? NSControlStateValueOn : NSControlStateValueOff];
        [g_target.quickSaveItem setEnabled:st->has_game];
        [g_target.quickLoadItem setEnabled:st->has_quicksave];
        [g_target.restartItem setEnabled:st->has_game];
        [g_target.cheatsItem setEnabled:st->has_game];
        [g_target.cheatsItem setTitle:st->cheats_enabled > 0
            ? [NSString stringWithFormat:@"金手指管理器... (已启用 %d 项)", st->cheats_enabled]
            : @"金手指管理器..."];

        [g_target.aspectAutoItem setState:st->aspect == NC_ASPECT_AUTO ? NSControlStateValueOn : NSControlStateValueOff];
        [g_target.aspect43Item setState:st->aspect == NC_ASPECT_4_3 ? NSControlStateValueOn : NSControlStateValueOff];
        [g_target.aspect169Item setState:st->aspect == NC_ASPECT_16_9 ? NSControlStateValueOn : NSControlStateValueOff];
        [g_target.aspectStretchItem setState:st->aspect == NC_ASPECT_STRETCH ? NSControlStateValueOn : NSControlStateValueOff];

        [g_target.fxaaItem setState:st->fxaa ? NSControlStateValueOn : NSControlStateValueOff];
        [g_target.upscaleBilinearItem setState:st->upscale == NC_UPSCALE_BILINEAR ? NSControlStateValueOn : NSControlStateValueOff];
        [g_target.upscaleSgsrItem setState:st->upscale == NC_UPSCALE_SGSR ? NSControlStateValueOn : NSControlStateValueOff];
        [g_target.fullscreenItem setState:st->fullscreen ? NSControlStateValueOn : NSControlStateValueOff];
    }
}

bool nc_mac_menu_poll(NcMacMenuAction *action, char *path_out, size_t path_cap)
{
    if (!g_target || g_target.pendingAction == NC_MENU_NONE) {
        return false;
    }
    *action = g_target.pendingAction;
    if (path_out && path_cap > 0) {
        if (g_target.pendingPath) {
            snprintf(path_out, path_cap, "%s", [g_target.pendingPath UTF8String]);
        } else {
            path_out[0] = 0;
        }
    }
    g_target.pendingAction = NC_MENU_NONE;
    g_target.pendingPath = nil;
    return true;
}

bool nc_mac_open_file_dialog(const char *title, const char *exts_csv, char *out, size_t out_cap)
{
    return run_open_panel(title ? [NSString stringWithUTF8String:title] : nil,
                          exts_csv ? [NSString stringWithUTF8String:exts_csv] : nil,
                          out, out_cap);
}

void nc_mac_show_error(const char *title, const char *detail)
{
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp activateIgnoringOtherApps:YES];
        NSAlert *alert = [[NSAlert alloc] init];
        [alert setAlertStyle:NSAlertStyleCritical];
        [alert setMessageText:(title && title[0]) ? [NSString stringWithUTF8String:title] : @"haku-based-mac 错误"];
        if (detail && detail[0]) {
            [alert setInformativeText:[NSString stringWithUTF8String:detail]];
        }
        [alert addButtonWithTitle:@"好"];
        [alert runModal];
    }
}

/* ---- 默认待机界面（带背景贴图、应用图标与快捷入口） ---- */

@interface HakuBasedMacIdleView : NSView
@property(nonatomic, strong) NSImage *appIcon;
@property(nonatomic, strong) NSButton *openBtn;
@property(nonatomic, strong) NSButton *helpBtn;
@end

static NSImage *load_app_icon_image(void)
{
    NSString *icnsPath = [[NSBundle mainBundle] pathForResource:@"AppIcon" ofType:@"icns"];
    if (icnsPath) {
        NSImage *img = [[NSImage alloc] initWithContentsOfFile:icnsPath];
        if (img) {
            return img;
        }
    }
    NSImage *named = [NSImage imageNamed:NSImageNameApplicationIcon];
    if (named) {
        return named;
    }
    return nil;
}

@implementation HakuBasedMacIdleView

- (instancetype)initWithFrame:(NSRect)frameRect
{
    self = [super initWithFrame:frameRect];
    if (self) {
        self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        self.appIcon = load_app_icon_image();

        self.openBtn = [NSButton buttonWithTitle:@"打开游戏镜像... (Cmd+O)"
                                          target:self
                                          action:@selector(onClickOpen:)];
        [self.openBtn setBezelStyle:NSBezelStyleRounded];
        [self.openBtn setControlSize:NSControlSizeLarge];
        [self.openBtn setKeyEquivalent:@""];
        [self addSubview:self.openBtn];

        self.helpBtn = [NSButton buttonWithTitle:@"快捷键说明"
                                          target:self
                                          action:@selector(onClickHelp:)];
        [self.helpBtn setBezelStyle:NSBezelStyleRounded];
        [self.helpBtn setControlSize:NSControlSizeLarge];
        [self addSubview:self.helpBtn];

        [self layoutControls];
    }
    return self;
}

- (void)onClickOpen:(id)sender
{
    (void)sender;
    if (g_target) {
        NSMenuItem *dummy = [[NSMenuItem alloc] init];
        [dummy setTag:NC_MENU_OPEN_ISO];
        [g_target onAction:dummy];
    }
}

- (void)onClickHelp:(id)sender
{
    if (g_target) {
        [g_target onShowShortcuts:sender];
    }
}

- (void)resizeSubviewsWithOldSize:(NSSize)oldSize
{
    [super resizeSubviewsWithOldSize:oldSize];
    [self layoutControls];
}

- (void)layoutControls
{
    NSRect b = self.bounds;
    CGFloat cx = b.size.width * 0.5;
    CGFloat cy = b.size.height * 0.5;

    CGFloat openW = 220.0, helpW = 120.0, btnH = 36.0, gap = 14.0;
    CGFloat totalW = openW + gap + helpW;
    CGFloat btnY = cy - 120.0;
    if (btnY < 56.0) {
        btnY = 56.0;
    }
    [self.openBtn setFrame:NSMakeRect(cx - totalW * 0.5, btnY, openW, btnH)];
    [self.helpBtn setFrame:NSMakeRect(cx - totalW * 0.5 + openW + gap, btnY, helpW, btnH)];
}

- (void)drawRect:(NSRect)dirtyRect
{
    (void)dirtyRect;
    NSRect b = self.bounds;

    /* 1. 深墨绿到玄黑径向渐变背景贴图 */
    NSColor *centerCol = [NSColor colorWithSRGBRed:0.06 green:0.18 blue:0.10 alpha:1.0];
    NSColor *edgeCol = [NSColor colorWithSRGBRed:0.03 green:0.05 blue:0.06 alpha:1.0];
    NSGradient *bgGrad = [[NSGradient alloc] initWithStartingColor:centerCol endingColor:edgeCol];
    [bgGrad drawInRect:b relativeCenterPosition:NSMakePoint(0.0, 0.15)];

    /* 2. 绘制细腻科技感透视网格贴图 */
    [[NSColor colorWithSRGBRed:0.16 green:0.65 blue:0.30 alpha:0.07] setStroke];
    NSBezierPath *grid = [NSBezierPath bezierPath];
    [grid setLineWidth:1.0];
    const CGFloat step = 40.0;
    for (CGFloat x = 0.0; x < b.size.width; x += step) {
        [grid moveToPoint:NSMakePoint(x, 0.0)];
        [grid lineToPoint:NSMakePoint(x, b.size.height)];
    }
    for (CGFloat y = 0.0; y < b.size.height; y += step) {
        [grid moveToPoint:NSMakePoint(0.0, y)];
        [grid lineToPoint:NSMakePoint(b.size.width, y)];
    }
    [grid stroke];

    /* 3. 中央柔光光晕 */
    CGFloat cx = b.size.width * 0.5;
    CGFloat cy = b.size.height * 0.5;
    NSGradient *glow = [[NSGradient alloc]
        initWithStartingColor:[NSColor colorWithSRGBRed:0.12 green:0.78 blue:0.32 alpha:0.22]
                  endingColor:[NSColor colorWithSRGBRed:0.12 green:0.78 blue:0.32 alpha:0.0]];
    NSRect glowRect = NSMakeRect(cx - 210.0, cy - 110.0, 420.0, 340.0);
    [glow drawInBezierPath:[NSBezierPath bezierPathWithOvalInRect:glowRect] relativeCenterPosition:NSZeroPoint];

    /* 4. 居中绘制应用图标贴图 */
    CGFloat iconSize = 148.0;
    NSRect iconRect = NSMakeRect(cx - iconSize * 0.5, cy + 28.0, iconSize, iconSize);
    if (self.appIcon) {
        [self.appIcon drawInRect:iconRect
                        fromRect:NSZeroRect
                       operation:NSCompositingOperationSourceOver
                        fraction:0.96];
    } else {
        [[NSColor colorWithSRGBRed:0.09 green:0.55 blue:0.24 alpha:0.9] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:iconRect xRadius:32.0 yRadius:32.0] fill];
    }

    /* 5. 主标题、副标题与拖放提示文字 */
    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    [ps setAlignment:NSTextAlignmentCenter];

    NSDictionary *titleAttr = @{
        NSFontAttributeName : [NSFont systemFontOfSize:34.0 weight:NSFontWeightBold],
        NSForegroundColorAttributeName : [NSColor colorWithWhite:0.96 alpha:1.0],
        NSParagraphStyleAttributeName : ps,
    };
    [@"haku-based-mac" drawInRect:NSMakeRect(0.0, cy - 22.0, b.size.width, 44.0) withAttributes:titleAttr];

    NSDictionary *subAttr = @{
        NSFontAttributeName : [NSFont systemFontOfSize:14.0 weight:NSFontWeightMedium],
        NSForegroundColorAttributeName : [NSColor colorWithSRGBRed:0.65 green:0.82 blue:0.70 alpha:0.92],
        NSParagraphStyleAttributeName : ps,
    };
    [@"初代 Xbox 原生模拟器 · Apple Silicon (Metal / FEXCore)"
        drawInRect:NSMakeRect(0.0, cy - 52.0, b.size.width, 24.0)
        withAttributes:subAttr];

    NSDictionary *hintAttr = @{
        NSFontAttributeName : [NSFont systemFontOfSize:12.5 weight:NSFontWeightRegular],
        NSForegroundColorAttributeName : [NSColor colorWithWhite:0.62 alpha:0.9],
        NSParagraphStyleAttributeName : ps,
    };
    [@"点击顶部菜单「文件 → 打开游戏镜像...」或将 .iso / .xiso 直接拖入此窗口即可启动"
        drawInRect:NSMakeRect(0.0, 20.0, b.size.width, 22.0)
        withAttributes:hintAttr];
}

@end

void nc_mac_attach_idle_view(void *ns_window)
{
    if (!ns_window) {
        return;
    }
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)ns_window;
        NSView *content = [win contentView];
        if (!content) {
            return;
        }
        HakuBasedMacIdleView *idle = [[HakuBasedMacIdleView alloc] initWithFrame:content.bounds];
        [content addSubview:idle];
    }
}

/* ---- 金手指管理面板（非模态，勾选即写入配置；实时代码立即生效，启动补丁需重启） ---- */

@interface HakuBasedMacCheatsPanel : NSObject <NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate>
@property(nonatomic, strong) NSPanel *panel;
@property(nonatomic, strong) NSTableView *table;
@property(nonatomic, strong) NSSearchField *search;
@property(nonatomic, strong) NSTextField *header;
@property(nonatomic, strong) NSTextField *status;
@property(nonatomic, strong) NSButton *restartBtn;
@property(nonatomic, strong) NSMutableArray<NSNumber *> *rows;   /* 过滤后的可见项序号 */
- (void)show;
- (void)reload;
@end

static HakuBasedMacCheatsPanel *g_cheats_panel;

static NSString *utf8(const char *s)
{
    return [NSString stringWithUTF8String:s ? s : ""] ?: @"";
}

@implementation HakuBasedMacCheatsPanel

- (instancetype)init
{
    self = [super init];
    if (self) {
        self.rows = [NSMutableArray array];
        [self build];
    }
    return self;
}

- (NSButton *)button:(NSString *)title action:(SEL)sel frame:(NSRect)f mask:(NSAutoresizingMaskOptions)m
{
    NSButton *b = [NSButton buttonWithTitle:title target:self action:sel];
    [b setBezelStyle:NSBezelStyleRounded];
    [b setFrame:f];
    [b setAutoresizingMask:m];
    return b;
}

- (void)build
{
    const CGFloat W = 780, H = 540;
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable |
                              NSWindowStyleMaskMiniaturizable;
    self.panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, W, H)
                                            styleMask:style
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
    [self.panel setTitle:@"金手指管理器"];
    [self.panel setReleasedWhenClosed:NO];
    [self.panel setMinSize:NSMakeSize(560, 320)];
    NSView *content = [self.panel contentView];

    self.header = [NSTextField labelWithString:@""];
    [self.header setFont:[NSFont boldSystemFontOfSize:14]];
    [self.header setFrame:NSMakeRect(14, H - 34, W - 28, 22)];
    [self.header setAutoresizingMask:NSViewWidthSizable | NSViewMinYMargin];
    [content addSubview:self.header];

    self.search = [[NSSearchField alloc] initWithFrame:NSMakeRect(14, H - 68, W - 28, 24)];
    [self.search setPlaceholderString:@"搜索金手指名称、英文原名或来源"];
    [self.search setDelegate:self];
    [self.search setAutoresizingMask:NSViewWidthSizable | NSViewMinYMargin];
    [content addSubview:self.search];

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(14, 84, W - 28, H - 68 - 84 - 8)];
    [scroll setHasVerticalScroller:YES];
    [scroll setBorderType:NSBezelBorder];
    [scroll setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
    self.table = [[NSTableView alloc] initWithFrame:scroll.bounds];
    [self.table setUsesAlternatingRowBackgroundColors:YES];
    [self.table setRowHeight:24];
    struct { NSString *ident, *title; CGFloat w; } cols[] = {
        {@"on", @"启用", 50}, {@"name", @"金手指名称", 320}, {@"kind", @"类型", 80}, {@"src", @"来源", 260},
    };
    for (size_t i = 0; i < sizeof(cols) / sizeof(cols[0]); i++) {
        NSTableColumn *c = [[NSTableColumn alloc] initWithIdentifier:cols[i].ident];
        [[c headerCell] setStringValue:cols[i].title];
        [c setWidth:cols[i].w];
        [self.table addTableColumn:c];
    }
    [self.table setDataSource:self];
    [self.table setDelegate:self];
    [scroll setDocumentView:self.table];
    [content addSubview:scroll];

    self.status = [NSTextField labelWithString:@""];
    [self.status setFrame:NSMakeRect(14, 54, W - 28, 20)];
    [self.status setAutoresizingMask:NSViewWidthSizable | NSViewMaxYMargin];
    [content addSubview:self.status];

    [content addSubview:[self button:@"导入 .etm / .xbtf..." action:@selector(onImport:)
                              frame:NSMakeRect(14, 14, 170, 30) mask:NSViewMaxXMargin | NSViewMaxYMargin]];
    [content addSubview:[self button:@"全部关闭" action:@selector(onDisableAll:)
                              frame:NSMakeRect(192, 14, 90, 30) mask:NSViewMaxXMargin | NSViewMaxYMargin]];
    self.restartBtn = [self button:@"保存并重启游戏" action:@selector(onRestart:)
                             frame:NSMakeRect(W - 14 - 80 - 8 - 140, 14, 140, 30) mask:NSViewMinXMargin | NSViewMaxYMargin];
    [content addSubview:self.restartBtn];
    [content addSubview:[self button:@"完成" action:@selector(onDone:)
                               frame:NSMakeRect(W - 14 - 80, 14, 80, 30) mask:NSViewMinXMargin | NSViewMaxYMargin]];
    [self.panel center];
}

- (void)show
{
    [self reload];
    [NSApp activateIgnoringOtherApps:YES];
    [self.panel makeKeyAndOrderFront:nil];
}

- (BOOL)item:(const NcMacCheatItem *)it matches:(NSString *)q
{
    if (q.length == 0) {
        return YES;
    }
    NSString *hay = [NSString stringWithFormat:@"%@\n%@\n%@\n%@", utf8(it->display_name), utf8(it->english_name),
                                               utf8(it->raw_name), utf8(it->source_name)];
    return [hay rangeOfString:q options:NSCaseInsensitiveSearch].location != NSNotFound;
}

- (void)reload
{
    const NcMacDiscMeta *m = nc_mac_cheats_disc_meta();
    if (m->valid) {
        [self.header setStringValue:[NSString stringWithFormat:@"%@   (Title ID %08X, v%u)",
                                                               m->title_name[0] ? utf8(m->title_name) : @"当前游戏",
                                                               m->title_id, m->version]];
    } else {
        [self.header setStringValue:@"尚未加载游戏"];
    }
    NSString *q = [self.search stringValue];
    [self.rows removeAllObjects];
    for (int i = 0; i < nc_mac_cheats_item_count(); i++) {
        if ([self item:nc_mac_cheats_item_at(i) matches:q]) {
            [self.rows addObject:@(i)];
        }
    }
    [self.table reloadData];
    [self updateStatus];
}

- (void)updateStatus
{
    const bool restart = nc_mac_cheats_needs_restart();
    NSString *msg;
    NSColor *col = [NSColor secondaryLabelColor];
    if (nc_mac_cheats_item_count() == 0) {
        msg = @"当前游戏暂无内置或已导入的金手指，可点击左下角导入 .etm / .xbtf 文件。";
    } else if (restart) {
        msg = @"启动补丁（.etm / .xbtf）的改动需要重启游戏后生效。";
        col = [NSColor systemOrangeColor];
    } else {
        msg = [NSString stringWithFormat:@"共 %d 项，已启用 %d 项。实时代码即时生效；启动补丁保存后需重启生效。",
                                         nc_mac_cheats_item_count(), nc_mac_cheats_enabled_count()];
    }
    [self.status setStringValue:msg];
    [self.status setTextColor:col];
    [self.restartBtn setEnabled:restart];
    [self.restartBtn setKeyEquivalent:restart ? @"\r" : @""];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tv
{
    return (NSInteger)self.rows.count;
}

- (NSView *)tableView:(NSTableView *)tv viewForTableColumn:(NSTableColumn *)col row:(NSInteger)row
{
    const int vi = [self.rows[(NSUInteger)row] intValue];
    const NcMacCheatItem *it = nc_mac_cheats_item_at(vi);
    if (!it) {
        return nil;
    }
    NSString *ident = [col identifier];
    if ([ident isEqualToString:@"on"]) {
        NSButton *b = [NSButton checkboxWithTitle:@"" target:self action:@selector(onCheck:)];
        [b setState:it->enabled ? NSControlStateValueOn : NSControlStateValueOff];
        [b setTag:vi];
        return b;
    }
    NSString *text;
    NSString *tip = nil;
    if ([ident isEqualToString:@"name"]) {
        text = utf8(it->display_name);
        tip = [NSString stringWithFormat:@"%@\n原始标签：%@", utf8(it->english_name), utf8(it->raw_name)];
    } else if ([ident isEqualToString:@"kind"]) {
        text = it->kind == NC_MAC_CHEAT_TEXT ? @"实时代码" : @"启动补丁";
    } else {
        text = it->kind == NC_MAC_CHEAT_TEXT ? @"cheats.txt" : [NSString stringWithFormat:@"%@ (%@)", utf8(it->source_name), utf8(it->detail)];
        tip = it->detail[0] ? utf8(it->detail) : nil;
    }
    NSTextField *t = [NSTextField labelWithString:text];
    [t setLineBreakMode:NSLineBreakByTruncatingTail];
    [t setToolTip:tip];
    return t;
}

- (void)onCheck:(NSButton *)sender
{
    nc_mac_cheats_toggle((int)[sender tag]);
    [self updateStatus];
    if (g_target) {
        NcMacMenuState st = {.has_game = true, .cheats_enabled = nc_mac_cheats_enabled_count()};
        [g_target.cheatsItem setTitle:st.cheats_enabled > 0
            ? [NSString stringWithFormat:@"金手指管理器... (已启用 %d 项)", st.cheats_enabled]
            : @"金手指管理器..."];
    }
}

- (void)controlTextDidChange:(NSNotification *)n
{
    [self reload];
}

- (void)onImport:(id)sender
{
    (void)sender;
    cheats_import_dialog();
}

- (void)onDisableAll:(id)sender
{
    (void)sender;
    nc_mac_cheats_disable_all();
    [self reload];
}

- (void)onRestart:(id)sender
{
    (void)sender;
    if (g_target) {
        g_target.pendingPath = nil;
        g_target.pendingAction = NC_MENU_RESTART;
    }
    [self.panel orderOut:nil];
}

- (void)onDone:(id)sender
{
    (void)sender;
    [self.panel orderOut:nil];
}

@end

static void cheats_panel_show(void)
{
    if (!g_cheats_panel) {
        g_cheats_panel = [[HakuBasedMacCheatsPanel alloc] init];
    }
    [g_cheats_panel show];
}

static void cheats_panel_reload(void)
{
    if (g_cheats_panel && [g_cheats_panel.panel isVisible]) {
        [g_cheats_panel reload];
    }
}

static void cheats_import_dialog(void)
{
    char path[2048];
    if (!run_open_panel(@"选择金手指文件 (.etm / .xbtf)", @"etm,xbtf", path, sizeof(path))) {
        return;
    }
    char summary[512] = "", err[512] = "";
    const bool ok = nc_mac_cheats_import_file(path, summary, sizeof(summary), err, sizeof(err));
    @autoreleasepool {
        NSAlert *alert = [[NSAlert alloc] init];
        [alert setAlertStyle:ok ? NSAlertStyleInformational : NSAlertStyleWarning];
        [alert setMessageText:ok ? @"金手指导入成功" : @"金手指导入失败"];
        [alert setInformativeText:utf8(ok ? summary : err)];
        [alert addButtonWithTitle:@"好"];
        [alert runModal];
    }
    cheats_panel_reload();
}
