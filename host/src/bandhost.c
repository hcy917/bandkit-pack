/*
 * bandhost.c — BandKit 卡包（卡面资源重定向主机）
 *
 * 分体设计：本模块只做「主机」——不含任何卡图，体积只有十几 KB。
 *   1. 资源包（.bpack）由手机助手经 CanopusConnect 导入，落在 /data/bandkit_pack/themes/<id>/；
 *   2. 当前启用哪个包由 /data/bandkit_pack/themes/active 里的一行 id 决定；
 *   3. 主机用 ctx->hook 的 POINTER 模式接管固件 LVGL POSIX 驱动的 open 槽，
 *      把 /resource/app/nfccard/<name> 的只读打开重定向到当前包的同名文件；
 *   4. 原生状态页：接管状态、当前资源包、开关、重新加载、重启。
 *
 * 不写 /resource、不碰系统分区、不需要表盘/快启/DIY 编辑器。
 */
#include "canopus_module_entry.h"
#include "canopus_ui.h"
#include "canopus_services.h"
#include <stdint.h>

#define MOD_ID    "bandkit_pack"
#ifdef BP_P65_043
#define MOD_VER   "0.3.6"
#else
#define MOD_VER   "0.3.0"
#endif
#define PACK_ROOT "/data/bandkit_pack/themes/"
#define ACTIVE_F  "/data/bandkit_pack/themes/active"

/* ---- 目标固件身份（与 Canopus/Corona 同源，逐固件独立、不可平移） ---- */
#if defined(BP_P65_043)
/* Exact P65 3.100.043 LVGL v9 POSIX profile (Corona core-evidence). */
#define GL_DRIVER       0x3c4501d0u
#define GL_CACHE        0x3c4501d4u
#define GL_CACHE_EXPECT 0u
#define GL_SLOT         0x3c4501dcu
#define GL_OPEN         0x0c7357d5u
#define TARGET_TAG      "RW6 / 3.100.043"
#elif defined(BP_T1028)
#define GL_DRIVER       0x200a2594u
#define GL_CACHE        0x200a2598u
#define GL_CACHE_EXPECT 0u
#define GL_SLOT         0x200a25a0u
#define GL_OPEN         0x0c2f8861u
#define GL_OPEN_B       0x0c2f88d9u
#define TARGET_TAG      "10 / 3.1.28"
#elif defined(BP_T1033)
#define GL_DRIVER       0x200a24ccu
#define GL_CACHE        0x200a24d0u
#define GL_CACHE_EXPECT 0u
#define GL_SLOT         0x200a24d8u
#define GL_OPEN         0x0c2aeea9u
#define GL_OPEN_B       0x0c2aef21u
#define TARGET_TAG      "10 / 3.1.33"
#elif defined(BP_T139) || defined(BP_T155)
#define GL_DRIVER       0x200bd3b8u
#define GL_CACHE        0x200bd3bcu
#define GL_CACHE_EXPECT 4096u
#define GL_SLOT         0x200bd3c4u
#define GL_OPEN         0x0c3a6195u
#define TARGET_TAG      "11 / 139-155"
#elif defined(BP_T179)
#define GL_DRIVER       0x200bd25cu
#define GL_CACHE        0x200bd260u
#define GL_CACHE_EXPECT 4096u
#define GL_SLOT         0x200bd268u
#define GL_OPEN         0x0c3a60c1u
#define TARGET_TAG      "11 / 179"
#elif defined(BP_T230)
#define GL_DRIVER       0x200bd288u
#define GL_CACHE        0x200bd28cu
#define GL_CACHE_EXPECT 4096u
#define GL_SLOT         0x200bd294u
#define GL_OPEN         0x0c3a6159u
#define TARGET_TAG      "11 / 230"
#else
#error "bandhost: 需要逐目标构建宏 BP_T1028 / BP_T1033 / BP_T139 / BP_T155 / BP_T179 / BP_T230"
#endif

struct card_ent {
    const char *name;
    uint16_t w, h;      /* 固件布局依赖的画布尺寸，必须与原厂一致 */
};

/* /resource/app/nfccard/：各固件独立的卡图白名单。 */
static const struct card_ent CARDS[] = {
#ifdef BP_P65_043
#define CARD(file, label) {file, 368, 226},
#include "cards_p65_043.inc"
#undef CARD
#else
    {"access_card_01.bin", 196, 120},
    {"access_card_02.bin", 196, 120},
    {"access_card_03.bin", 368, 226},
    {"access_card_04.bin", 368, 226},
    {"access_card_sdoor.bin", 195, 120},
    {"access_card_work.bin", 196, 120},
    {"bank_card_mastercard.bin", 384, 240},
    {"car_card_biyadi.bin", 196, 120},
    {"car_card_bmw.bin", 196, 120},
    {"car_card_brnd.bin", 196, 120},
    {"car_card_fangchengbao.bin", 196, 120},
    {"car_card_iccoa.bin", 196, 120},
    {"car_card_lot1.bin", 196, 120},
    {"car_card_mini.bin", 196, 120},
    {"car_card_motor.bin", 256, 120},
    {"car_card_tengshi.bin", 196, 120},
    {"car_card_xia1.bin", 176, 108},
    {"car_card_xiao.bin", 196, 120},
    {"car_card_yangwang.bin", 196, 120},
    {"car_card_yu7.bin", 196, 120},
#endif
};
#define NCARD (sizeof(CARDS) / sizeof(CARDS[0]))

typedef int (*bp_open_fn)(void *, const char *, int);

static char s_src[NCARD][48];
static char s_dst[NCARD][112];
static uint8_t s_iobuf[512];
static uint32_t s_hits;          /* 已重定向的读图次数（诊断用） */
static char s_last_bin[44];      /* 最近一次被打开的 .bin 文件名（诊断用） */

static uint32_t s_ready_mask;
static uint32_t s_armed;
static int32_t  s_hook_id = -1;
static const void *s_driver;
static uintptr_t s_orig;

static const struct canopus_context_v1 *s_ctx;
static struct canopus_ui_context_v1 *s_ui;

static uint32_t s_enabled = 1u;
static int32_t  s_imp_fd = -1;      /* 导入中的目标文件 */
static uint32_t s_imp_idx;          /* 已收完的文件数 */
static uint32_t s_imp_expect;       /* BEGIN 声明的文件数 */
static uint32_t s_imp_got;          /* 当前文件已收字节 */
static uint32_t s_imp_want;         /* 当前文件应有字节 */
static uint32_t s_imp_seq;          /* 当前文件分片序号 */
static uint32_t s_imp_active;       /* 正在导入 */
static char s_imp_id[20];
static char s_imp_path[112];   /* 暂存：<name>.part */
static char s_imp_final[112];  /* 落地：<name> */
static char s_imp_name[40];
static uint32_t s_imp_ok;
static char s_pack_id[24];
static char s_pack_name[40];
static uint32_t s_pack_n;   /* 资源包声明张数 */      /* 当前资源包声明的卡面张数（可少于 NCARD） */
static char s_msg[80];

/* ------------------------------- 小工具 ------------------------------- */

static uint32_t atou(const char *s);

static uint32_t slen(const char *s)
{
    uint32_t n = 0u;
    while (s[n] != '\0') n++;
    return n;
}

static void scopy(char *d, const char *s)
{
    while ((*d++ = *s++) != '\0') { }
}

static void sappend(char *d, const char *s)
{
    scopy(d + slen(d), s);
}

static void sset(char *dst, uint32_t cap, const char *text)
{
    uint32_t i = 0u;
    if (!dst || cap == 0u) return;
    while (i + 1u < cap && text[i] != '\0') { dst[i] = text[i]; i++; }
    dst[i] = '\0';
}

static int seq(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) { a++; b++; }
    return *a == *b;
}

static void u32str(char *out, uint32_t v)
{
    char tmp[10];
    uint32_t n = 0u, i;
    do { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v != 0u);
    for (i = 0u; i < n; i++) out[i] = tmp[n - 1u - i];
    out[n] = '\0';
}

/* 取第一行：去掉尾部的 \r \n 与空格，最长 cap-1 */
static void first_line(char *dst, uint32_t cap, const char *src, uint32_t len)
{
    uint32_t i = 0u;
    while (i < len && src[i] != '\0' && src[i] != '\n' && src[i] != '\r' && i + 1u < cap) {
        dst[i] = src[i];
        i++;
    }
    while (i > 0u && dst[i - 1u] == ' ') i--;
    dst[i] = '\0';
}

/* 取第 n 行（1 起）：pack.txt = 名字 / v版本 / <张数> cards */
static void nth_line(char *dst, uint32_t cap, const char *src, uint32_t len, uint32_t want)
{
    uint32_t i = 0u, j = 0u, line = 1u;
    dst[0] = '\0';
    while (i < len && line < want) { if (src[i] == '\n') line++; i++; }
    if (line < want) return;
    while (i < len && src[i] != '\n' && src[i] != '\r' && j + 1u < cap) dst[j++] = src[i++];
    while (j > 0u && (dst[j - 1u] == ' ' || dst[j - 1u] == '\r')) j--;
    dst[j] = '\0';
}

/* 取第二行（兼容旧格式）；没有就返回空 */
static void second_line(char *dst, uint32_t cap, const char *src, uint32_t len)
{
    uint32_t i = 0u, j = 0u;
    dst[0] = '\0';
    while (i < len && src[i] != '\n') i++;
    if (i >= len) return;
    i++;
    while (i < len && src[i] != '\n' && src[i] != '\r' && j + 1u < cap) dst[j++] = src[i++];
    while (j > 0u && dst[j - 1u] == ' ') j--;
    dst[j] = '\0';
}

/* ------------------------------- open 包装 ------------------------------- */

/* 在固件 LVGL 的调用上下文里执行：只做路径比较与原函数转发。 */
static int bp_open(void *drv, const char *path, int mode)
{
    bp_open_fn orig = (bp_open_fn)s_orig;
#ifndef BP_P65_043
    const char *base;
    const char *p;
#endif
    uint32_t i;
    if (!orig) return -1;

#ifdef BP_P65_043
    /* The '/' driver receives a relative path and prepends the slash itself. */
    if (path && mode == 2 && s_armed && drv == s_driver) {
        for (i = 0; i < NCARD; ++i) {
            if ((s_ready_mask & (1u << i)) && seq(path, s_src[i] + 1)) {
                int r = orig(drv, s_dst[i] + 1, mode);
                if (r != 0 && r != -1) { s_hits++; return r; }
                break;
            }
        }
    }
#else
    /* 只按文件名匹配：固件可能传 "/resource/app/nfccard/x.bin"，也可能传相对路径或别的目录，
     * 卡图名是唯一的，认名字最稳。 */
    if (path != 0 && path[0] != '\0') {
        base = path;
        for (p = path; *p != '\0'; p++) if (*p == '/') base = p + 1;
        if (base[0] != '\0') {
            if (s_armed && drv == s_driver) {
                for (i = 0u; i < NCARD; i++) {
                    if ((s_ready_mask & (1u << i)) && seq(base, CARDS[i].name)) {
                        int r = orig(drv, s_dst[i], mode);
                        if (r != 0 && r != -1) { s_hits++; return r; }
                        break;
                    }
                }
            }
        }
    }
#endif
    return orig(drv, path, mode);
}

/* ------------------------------- 资源包 ------------------------------- */

/* 卡图合法：LVGL v9 头（0x19）+ 与原厂一致的宽高 */
static int img_ok(const struct canopus_context_v1 *ctx, const char *path, uint16_t w, uint16_t h)
{
    uint8_t hdr[12];
    int32_t fd;
    int32_t n;
    int ok;
    if (!ctx || !ctx->fs || !ctx->fs->open) return 0;
    fd = ctx->fs->open(ctx, path, CANOPUS_FS_READ);
    if (fd < 0) return 0;
    n = ctx->fs->read(ctx, fd, hdr, (uint32_t)sizeof(hdr));
    (void)ctx->fs->close(ctx, fd);
    if (n != (int32_t)sizeof(hdr) || hdr[0] != 0x19) return 0;
    ok = ((uint16_t)(hdr[4] | (hdr[5] << 8)) == w) && ((uint16_t)(hdr[6] | (hdr[7] << 8)) == h);
    return ok;
}

/* 读 active → 组路径 → 校验目标卡图。返回就绪张数。 */
static uint32_t load_pack(const struct canopus_context_v1 *ctx)
{
    static const char prefix[] = "/resource/app/nfccard/";
    char buf[64];
    char act[24];
    char base[96];
    char inf[112];
    uint32_t i, n = 0u;
    int32_t rd;

    s_ready_mask = 0u;
    s_pack_id[0] = '\0';
    s_pack_name[0] = '\0';
    s_pack_n = 0u;
    if (!ctx || !ctx->fs || !ctx->fs->open || !ctx->fs->read || !ctx->fs->read_all) return 0u;

    rd = ctx->fs->read_all(ctx, ACTIVE_F, buf, (uint32_t)sizeof(buf) - 1u);
    if (rd <= 0) return 0u;
    first_line(act, (uint32_t)sizeof(act), buf, (uint32_t)rd);
    if (act[0] == '\0' || act[0] == '/') return 0u;

    sset(s_pack_id, (uint32_t)sizeof(s_pack_id), act);
    base[0] = '\0';
    sappend(base, PACK_ROOT);
    sappend(base, act);

    /* 包内自述：第一行显示名 */
    inf[0] = '\0';
    sappend(inf, base);
    sappend(inf, "/pack.txt");
    rd = ctx->fs->read_all(ctx, inf, buf, (uint32_t)sizeof(buf) - 1u);
    if (rd > 0) {
        char cnt[12];
        first_line(s_pack_name, (uint32_t)sizeof(s_pack_name), buf, (uint32_t)rd);
        nth_line(cnt, (uint32_t)sizeof(cnt), buf, (uint32_t)rd, 3u);
        s_pack_n = atou(cnt);
        if (s_pack_n == 0u) {
            second_line(cnt, (uint32_t)sizeof(cnt), buf, (uint32_t)rd);
            s_pack_n = atou(cnt);
        }
        if (s_pack_n > NCARD) s_pack_n = NCARD;
    }

    for (i = 0u; i < NCARD; i++) {
        s_src[i][0] = '\0';
        sappend(s_src[i], prefix);
        sappend(s_src[i], CARDS[i].name);
        s_dst[i][0] = '\0';
        sappend(s_dst[i], base);
        sappend(s_dst[i], "/");
        sappend(s_dst[i], CARDS[i].name);
        if (img_ok(ctx, s_dst[i], CARDS[i].w, CARDS[i].h)) {
            s_ready_mask |= (1u << i);
            n++;
        }
    }
    return n;
}

static uint32_t count_ready(void)
{
    uint32_t i, n = 0u;
    for (i = 0u; i < NCARD; i++) if (s_ready_mask & (1u << i)) n++;
    return n;
}

/* ------------------------------- 钩子 ------------------------------- */

static int hook_on(const struct canopus_context_v1 *ctx)
{
    volatile uint8_t *drv = (volatile uint8_t *)(uintptr_t)GL_DRIVER;
    volatile uint32_t *cache = (volatile uint32_t *)(uintptr_t)GL_CACHE;
    volatile uintptr_t *slot = (volatile uintptr_t *)(uintptr_t)GL_SLOT;
    uintptr_t cur, orig = 0;
    int32_t id;

    if (s_armed) return 0;
    if (!ctx || !ctx->hook || !ctx->hook->install) {
        sset(s_msg, sizeof(s_msg), "当前宿主没有 hook 服务");
        return -1;
    }
    if (*drv != (uint8_t)'/' || *cache != (uint32_t)GL_CACHE_EXPECT) {
        sset(s_msg, sizeof(s_msg), "固件身份校验不匹配");
        return -1;
    }
#if defined(GL_OPEN_B) && !defined(BP_HOST_SKIP_DRIVER_TAIL)
    /* 手环 10：再核对 open B 与保留字（主机测试里 32 位字段会与 64 位槽重叠，故可跳过） */
    if (*(volatile uint32_t *)(uintptr_t)(GL_DRIVER + 8u) != 0u ||
        *(volatile uint32_t *)(uintptr_t)(GL_DRIVER + 16u) != (uint32_t)GL_OPEN_B) {
        sset(s_msg, sizeof(s_msg), "固件身份校验不匹配");
        return -1;
    }
#endif
    cur = *slot;
    s_driver = (const void *)(uintptr_t)GL_DRIVER;

    if (cur == (uintptr_t)bp_open) {          /* 已经在链上：只重新接管 */
        if (s_orig == 0u) s_orig = (uintptr_t)GL_OPEN;
        s_armed = 1u;
        return 0;
    }
    if (cur == 0u) {
        sset(s_msg, sizeof(s_msg), "open 槽为空，固件不支持");
        return -1;
    }
    /* 槽里可能是别的重定向模块（例如 Corona）。不抢、不报错：
     * 叠在它上面，认不出我们的卡图时原样转发给它，两边都能用。 */
    s_orig = cur;
    id = ctx->hook->install(ctx, (uintptr_t)GL_SLOT, (uintptr_t)bp_open, &orig, CANOPUS_HOOK_POINTER);
    if (id < 0) { sset(s_msg, sizeof(s_msg), "hook 安装失败"); s_orig = 0; return -1; }
    if (orig != cur) {
        (void)ctx->hook->uninstall(ctx, id);
        sset(s_msg, sizeof(s_msg), "hook 原值变化，已放弃接管");
        s_orig = 0;
        return -1;
    }
    s_hook_id = id;
    s_armed = 1u;
    return 0;
}

static void hook_off(const struct canopus_context_v1 *ctx)
{
    volatile uintptr_t *slot = (volatile uintptr_t *)(uintptr_t)GL_SLOT;

    s_armed = 0u;
    /* 只有我们还站在链顶时才拆：如果后来又有模块（如 Corona）叠在我们上面，
     * 拆自己会把它的入口一起抹掉，所以只停止匹配、保留转发层。 */
    if (s_hook_id >= 0 && *slot == (uintptr_t)bp_open &&
        ctx && ctx->hook && ctx->hook->uninstall) {
        (void)ctx->hook->uninstall(ctx, s_hook_id);
        s_hook_id = -1;
        s_orig = 0;
        s_driver = 0;
    }
}

/* 按当前资源包与开关，重新决定是否接管。 */
static void sync_state(const struct canopus_context_v1 *ctx)
{
    uint32_t n = load_pack(ctx);
    if (!s_enabled) { hook_off(ctx); return; }
    if (n == 0u) { hook_off(ctx); return; }
    (void)hook_on(ctx);
}

/* --------------------------- 已导入资源包列表 --------------------------- */

#define MAX_PACKS 8u

struct pack_ent {
    char id[24];
    char name[28];
    uint32_t n;
};

static struct pack_ent s_pks[MAX_PACKS];
static uint32_t s_pk_cnt;
static uint32_t s_page;       /* 0 = 主页面，1 = 资源包列表（同页换内容，不推固件页栈） */
static uint32_t s_del_armed;  /* 卸载二次确认：第一次点只上膛 */

static void scan_packs(const struct canopus_context_v1 *ctx)
{
    void *dir;
    struct canopus_fs_dirent ent;
    char buf[96];
    s_pk_cnt = 0u;
    if (!ctx || !ctx->fs || !ctx->fs->opendir || !ctx->fs->readdir ||
        !ctx->fs->closedir || !ctx->fs->read_all) return;
    dir = ctx->fs->opendir(ctx, PACK_ROOT);
    if (!dir) return;
    while (s_pk_cnt < MAX_PACKS && ctx->fs->readdir(ctx, dir, &ent) == 0) {
        char inf[112];
        int32_t rd;
        if (!ent.is_dir || ent.name[0] == '.' || ent.name[0] == '\0') continue;
        if (seq(ent.name, "active")) continue;
        inf[0] = '\0';
        sappend(inf, PACK_ROOT);
        sappend(inf, ent.name);
        sappend(inf, "/pack.txt");
        rd = ctx->fs->read_all(ctx, inf, buf, (uint32_t)sizeof(buf) - 1u);
        if (rd <= 0) continue;
        sset(s_pks[s_pk_cnt].id, (uint32_t)sizeof(s_pks[s_pk_cnt].id), ent.name);
        first_line(s_pks[s_pk_cnt].name, (uint32_t)sizeof(s_pks[s_pk_cnt].name), buf, (uint32_t)rd);
        if (s_pks[s_pk_cnt].name[0] == '\0')
            sset(s_pks[s_pk_cnt].name, (uint32_t)sizeof(s_pks[s_pk_cnt].name), s_pks[s_pk_cnt].id);
        {
            char cnt[12];
            nth_line(cnt, (uint32_t)sizeof(cnt), buf, (uint32_t)rd, 3u);
            s_pks[s_pk_cnt].n = atou(cnt);
            if (s_pks[s_pk_cnt].n == 0u) {
                second_line(cnt, (uint32_t)sizeof(cnt), buf, (uint32_t)rd);
                s_pks[s_pk_cnt].n = atou(cnt);
            }
        }
        s_pk_cnt++;
    }
    (void)ctx->fs->closedir(ctx, dir);
}

/* --------------------------- 资源包导入（蓝牙） --------------------------- */

static int pack_id_ok(const char *id)
{
    if (!id || !*id || slen(id) >= sizeof(s_imp_id) || seq(id, ".") || seq(id, "..")) return 0;
    for (; *id; ++id) if (*id == '/' || *id == '\\' || (uint8_t)*id < 32u) return 0;
    return 1;
}

static int is_name_ok(const char *n)
{
    uint32_t i;
    for (i = 0u; i < NCARD; i++) if (seq(n, CARDS[i].name)) return 1;
    return 0;
}

static int b64v(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* 解 base64 到 s_iobuf，返回解出字节数（非法字符跳过，遇到 '=' 结束） */
static int32_t b64dec(const char *src, uint8_t *out, uint32_t cap)
{
    uint32_t acc = 0u, n = 0u, o = 0u;
    while (*src != '\0') {
        int v = b64v(*src++);
        if (v < 0) { if (*src == '=' || src[-1] == '=') break; continue; }
        acc = (acc << 6) | (uint32_t)v;
        n += 6u;
        if (n >= 8u) {
            n -= 8u;
            if (o >= cap) return -1;
            out[o++] = (uint8_t)((acc >> n) & 0xFFu);
        }
    }
    return (int32_t)o;
}

static void imp_reply(const struct canopus_context_v1 *ctx, const char *text)
{
    if (ctx && ctx->connect && ctx->connect->send)
        (void)ctx->connect->send(ctx, CANOPUS_CONNECT_TEXT, text, slen(text));
}

static void imp_abort(const struct canopus_context_v1 *ctx)
{
    if (s_imp_fd >= 0 && ctx && ctx->fs && ctx->fs->close) (void)ctx->fs->close(ctx, s_imp_fd);
    s_imp_fd = -1;
    s_imp_active = 0u;
    s_imp_idx = 0u;
    s_imp_got = 0u;
    s_imp_seq = 0u;
}

/* 参数字段切片：把 line 按 '|' 切成最多 n 段（原地把 '|' 换成 '\0'） */
static uint32_t split(char *line, char **out, uint32_t n)
{
    uint32_t k = 0u;
    if (n == 0u) return 0u;
    out[k++] = line;
    while (*line != '\0' && k < n) {
        if (*line == '|') { *line = '\0'; out[k++] = line + 1; }
        line++;
    }
    return k;
}

static uint32_t atou(const char *s)
{
    uint32_t v = 0u;
    while (*s >= '0' && *s <= '9') { v = v * 10u + (uint32_t)(*s - '0'); s++; }
    return v;
}

static void write_pack_info(const struct canopus_context_v1 *ctx)
{
    char inf[112];
    char body[64];
    inf[0] = '\0';
    sappend(inf, PACK_ROOT);
    sappend(inf, s_imp_id);
    sappend(inf, "/pack.txt");
    body[0] = '\0';
    sset(body, sizeof(body), s_imp_name[0] ? s_imp_name : s_imp_id);
    sappend(body, "\nv");
    sappend(body, MOD_VER);
    sappend(body, "\n");
    {
        char num[12];
        num[0] = '\0';
        u32str(num, s_imp_expect);
        sappend(body, num);
    }
    sappend(body, " cards\n");
    if (ctx && ctx->fs && ctx->fs->write_all)
        (void)ctx->fs->write_all(ctx, inf, body, slen(body));
}

static void on_connect(const struct canopus_context_v1 *ctx, uint32_t kind,
                       const void *data, uint32_t len, void *user_data);

static int pack_del(const struct canopus_context_v1 *ctx, const char *id);

/* 处理一条导入指令 */
static void imp_line(const struct canopus_context_v1 *ctx, char *line)
{
    char *f[5];
    uint32_t n;
    if (line[0] != 'P' || line[1] != ':') return;
    n = split(line + 2, f, 5u);

    if (n >= 3u && seq(f[0], "BEGIN")) {
        char dir[112];
        imp_abort(ctx);
        if (!is_name_ok(CARDS[0].name)) { imp_reply(ctx, "P:ERR|nofs"); return; }
        if (!pack_id_ok(f[1])) { imp_reply(ctx, "P:ERR|name"); return; }
        sset(s_imp_id, sizeof(s_imp_id), f[1]);
        s_imp_expect = atou(f[2]);
        if (s_imp_id[0] == '\0' || s_imp_expect == 0u || s_imp_expect > NCARD) {
            imp_reply(ctx, "P:ERR|count");
            return;
        }
        s_imp_name[0] = '\0';
        if (n >= 4u) sset(s_imp_name, sizeof(s_imp_name), f[3]);
        dir[0] = '\0';
        sappend(dir, PACK_ROOT);
        sappend(dir, s_imp_id);
        if (ctx->fs->mkdir) {
            (void)ctx->fs->mkdir(ctx, "/data/bandkit_pack");
            (void)ctx->fs->mkdir(ctx, "/data/bandkit_pack/themes");
            (void)ctx->fs->mkdir(ctx, dir);
        }
        s_imp_active = 1u;
        s_imp_ok = 0u;
        imp_reply(ctx, "P:GO");
        return;
    }

    if (!s_imp_active && !seq(f[0], "DEL") && !seq(f[0], "QUERY")) {
        imp_reply(ctx, "P:ERR|state"); return;
    }

    if (n >= 3u && seq(f[0], "F")) {
        if (!is_name_ok(f[1])) { imp_reply(ctx, "P:ERR|name"); return; }
        if (s_imp_fd >= 0) { (void)ctx->fs->close(ctx, s_imp_fd); s_imp_fd = -1; }
        s_imp_path[0] = '\0';
        sappend(s_imp_path, PACK_ROOT);
        sappend(s_imp_path, s_imp_id);
        sappend(s_imp_path, "/");
        sappend(s_imp_path, f[1]);
        s_imp_final[0] = '\0';
        /* 先拼最终路径，再改成 .part 暂存：整份收齐才改名，蓝牙中断不会毁掉已有卡面 */
        sappend(s_imp_final, s_imp_path);
        s_imp_path[0] = '\0';
        sappend(s_imp_path, PACK_ROOT);
        sappend(s_imp_path, s_imp_id);
        sappend(s_imp_path, "/");
        sappend(s_imp_path, f[1]);
        sappend(s_imp_path, ".part");
        s_imp_want = atou(f[2]);
        s_imp_got = 0u;
        s_imp_seq = 0u;
        s_imp_fd = ctx->fs->open(ctx, s_imp_path, CANOPUS_FS_WRITE | CANOPUS_FS_TRUNC);
        if (s_imp_fd < 0) { imp_reply(ctx, "P:ERR|open"); return; }
        imp_reply(ctx, "P:FOK");
        return;
    }

    if (n >= 3u && seq(f[0], "D")) {
        int32_t got;
        uint32_t seqno = atou(f[1]);
        if (s_imp_fd < 0) { imp_reply(ctx, "P:ERR|nofile"); return; }
        if (seqno != s_imp_seq + 1u) { imp_reply(ctx, "P:ERR|seq"); return; }
        got = b64dec(f[2], s_iobuf, (uint32_t)sizeof(s_iobuf));
        if (got <= 0) { imp_reply(ctx, "P:ERR|b64"); return; }
        {
            uint32_t done = 0u;
            while (done < (uint32_t)got) {
                int32_t w = ctx->fs->write(ctx, s_imp_fd, s_iobuf + done, (uint32_t)got - done);
                if (w <= 0) { imp_reply(ctx, "P:ERR|write"); return; }
                done += (uint32_t)w;
            }
        }
        s_imp_seq = seqno;
        s_imp_got += (uint32_t)got;
        return;
    }

    if (seq(f[0], "E")) {
        int ok;
        if (s_imp_fd < 0) { imp_reply(ctx, "P:ERR|nofile"); return; }
        (void)ctx->fs->close(ctx, s_imp_fd);
        s_imp_fd = -1;
        ok = (s_imp_got == s_imp_want);
        if (!ok) { imp_reply(ctx, "P:ERR|len"); return; }
#ifdef BP_P65_043
        if (!img_ok(ctx, s_imp_path, 368, 226)) {
            if (ctx->fs->remove) (void)ctx->fs->remove(ctx, s_imp_path);
            imp_reply(ctx, "P:ERR|size"); return;
        }
#endif
        if (ctx->fs->remove) (void)ctx->fs->remove(ctx, s_imp_final);
        if (!ctx->fs->rename || ctx->fs->rename(ctx, s_imp_path, s_imp_final) != 0) {
            imp_reply(ctx, "P:ERR|rename");
            return;
        }
        s_imp_idx++;
        imp_reply(ctx, "P:EOK");
        return;
    }

    if (seq(f[0], "DONE")) {
        if (s_imp_fd >= 0) { (void)ctx->fs->close(ctx, s_imp_fd); s_imp_fd = -1; }
        if (s_imp_idx != s_imp_expect) { s_imp_active = 0u; imp_reply(ctx, "P:ERR|incomplete"); return; }
        s_imp_ok = s_imp_idx;
        s_imp_active = 0u;
        write_pack_info(ctx);
        s_pack_id[0] = '\0';
        {
            char act[40];
            act[0] = '\0';
            sappend(act, s_imp_id);
            sappend(act, "\n");
            if (ctx->fs->write_all) (void)ctx->fs->write_all(ctx, ACTIVE_F, act, slen(act));
        }
        sync_state(ctx);
        s_msg[0] = '\0';
        if (s_armed) sset(s_msg, sizeof(s_msg), "导入完成 · 已生效，进卡包即见新卡面");
        else sset(s_msg, sizeof(s_msg), "已导入：接管未成功，见上方提示");
        {
            char ok[16];
            ok[0] = '\0';
            sset(ok, sizeof(ok), "P:OK|");
            u32str(ok + slen(ok), s_imp_idx);
            imp_reply(ctx, ok);
        }
        return;
    }

    if (seq(f[0], "DEL")) {
        int del_n;
        const char *id = (n >= 2u && f[1][0] != '\0') ? f[1] : s_pack_id;
        if (id[0] == '\0') { imp_reply(ctx, "P:NONE"); return; }
        if (!pack_id_ok(id)) { imp_reply(ctx, "P:ERR|name"); return; }
        del_n = pack_del(ctx, id);
        if (ctx->fs->remove) (void)ctx->fs->remove(ctx, ACTIVE_F);
        s_ready_mask = 0u;
        s_pack_id[0] = '\0';
        s_pack_name[0] = '\0';
        s_pack_n = 0u;
        hook_off(ctx);
        imp_reply(ctx, del_n > 0 ? "P:OK|0" : "P:NONE");
        return;
    }

    if (seq(f[0], "QUERY")) {
        imp_reply(ctx, (s_pack_n > 0u && count_ready() == s_pack_n) ? "P:HAVE" : "P:NONE");
        return;
    }
    imp_reply(ctx, "P:ERR|cmd");
}

static void on_connect(const struct canopus_context_v1 *ctx, uint32_t kind,
                       const void *data, uint32_t len, void *user_data)
{
    static char line[512];
    (void)user_data;
    if (kind != CANOPUS_CONNECT_TEXT || !data || len == 0u || len >= sizeof(line)) return;
    /* Connect provides a byte span, not necessarily a terminated C string. */
    for (uint32_t i = 0; i < len; ++i) line[i] = ((const char *)data)[i];
    line[len] = 0;
    imp_line(ctx, line);
}

/* ------------------------------- 界面 ------------------------------- */

enum { EV_TOGGLE = 1, EV_RELOAD = 2, EV_PACKS = 3, EV_STOCK = 60, EV_BACK = 61, EV_DEL = 62 };
#define EV_PICK_BASE 100u

static int32_t add_status(const struct canopus_context_v1 *ctx, struct canopus_ui_tree_v1 *tree,
                          uint32_t key, const char *label, const char *value)
{
    struct canopus_ui_status_row_props_v1 p;
    p.struct_size = (uint32_t)sizeof(p);
    p.label = label; p.label_len = slen(label);
    p.value = value; p.value_len = slen(value);
    return ctx->ui->status_row(tree, key, &p);
}

static int32_t add_action(const struct canopus_context_v1 *ctx, struct canopus_ui_tree_v1 *tree,
                          uint32_t key, const char *label, const char *detail, uint32_t ev, uint32_t en)
{
    struct canopus_ui_action_row_props_v1 p;
    p.struct_size = (uint32_t)sizeof(p);
    p.label = label; p.label_len = slen(label);
    p.detail = detail; p.detail_len = slen(detail);
    p.event_id = ev; p.enabled = en;
    return ctx->ui->action_row(tree, key, &p);
}

static void status_value(char *out, uint32_t cap)
{
    char num[12];
    uint32_t n = count_ready();
    out[0] = '\0';
    if (s_armed) sappend(out, "已接管 ");
    else if (s_enabled) sappend(out, "待生效 ");
    else sappend(out, "已关闭 ");
    u32str(num, n);
    sset(out + slen(out), cap - slen(out), num);
    if (s_pack_n > 0u) {
        char tot[12];
        tot[0] = '\0';
        u32str(tot, s_pack_n);
        sset(out + slen(out), cap - slen(out), "/");
        sset(out + slen(out), cap - slen(out), tot);
        sset(out + slen(out), cap - slen(out), " 张");
    } else {
        sset(out + slen(out), cap - slen(out), " 张");
    }
}

/* 删掉一个资源包：包内文件是固定的（pack.txt / images.json + 卡图 + 可能的 .part），
 * 逐名删掉，再尽力删空目录（FS v2 才有 rmdir，没有就留个空壳，主页面也看不到它）。 */
static int pack_del(const struct canopus_context_v1 *ctx, const char *id)
{
    char base[64], f[128];
    uint32_t i;
    int removed = 0;
    if (!ctx || !ctx->fs || !ctx->fs->remove || !id || id[0] == '\0') return 0;

    base[0] = '\0';
    sappend(base, PACK_ROOT);
    sappend(base, id);

    f[0] = '\0'; sappend(f, base); sappend(f, "/pack.txt");
    if (ctx->fs->remove(ctx, f) == 0) removed++;
    f[0] = '\0'; sappend(f, base); sappend(f, "/images.json");
    (void)ctx->fs->remove(ctx, f);

    for (i = 0u; i < NCARD; i++) {
        f[0] = '\0'; sappend(f, base); sappend(f, "/"); sappend(f, CARDS[i].name);
        if (ctx->fs->remove(ctx, f) == 0) removed++;
        f[0] = '\0'; sappend(f, base); sappend(f, "/"); sappend(f, CARDS[i].name);
        sappend(f, ".part");
        (void)ctx->fs->remove(ctx, f);
    }
    if (canopus_services_has(ctx, CANOPUS_SVC_FS, 2u) && ctx->fs->rmdir)
        (void)ctx->fs->rmdir(ctx, base);
    return removed;
}

static void use_pack(const struct canopus_context_v1 *ctx, const char *id)
{
    char act[40];
    act[0] = '\0';
    sappend(act, id);
    sappend(act, "\n");
    if (ctx && ctx->fs && ctx->fs->write_all)
        (void)ctx->fs->write_all(ctx, ACTIVE_F, act, slen(act));
}

/* 主页面：状态一行 + 资源包 + 立即重载 + 开关（照 Corona 的三行式） */
static int32_t render_main_page(const struct canopus_context_v1 *ctx,
                               struct canopus_ui_context_v1 *ui, int minimal)
{
    struct canopus_ui_tree_v1 *tree = 0;
    struct canopus_ui_navigation_page_props_v1 page;
    struct canopus_ui_section_props_v1 sec;
    struct canopus_ui_switch_row_props_v1 sw;
    char sv[56], pk[72];
    const char *title = "BandKit 卡包";
    int32_t rc;

    rc = ctx->ui->tree_begin(ui, &tree);
    if (rc != CANOPUS_UI_OK || !tree) return rc != CANOPUS_UI_OK ? rc : -1;

    page.struct_size = (uint32_t)sizeof(page); page.title = title; page.title_len = slen(title);
    rc = ctx->ui->navigation_page(tree, 1u, &page);
    if (rc == CANOPUS_UI_OK) {
        const char *st = "状态";
        sec.struct_size = (uint32_t)sizeof(sec); sec.title = st; sec.title_len = slen(st);
        rc = ctx->ui->section(tree, 2u, &sec);
    }
    status_value(sv, (uint32_t)sizeof(sv));
    if (rc == CANOPUS_UI_OK) rc = add_status(ctx, tree, 3u, "当前", s_msg[0] ? s_msg : sv);

    pk[0] = '\0';
    sappend(pk, "管理已导入的包");
    (void)s_pack_n;
    if (rc == CANOPUS_UI_OK) rc = add_action(ctx, tree, 4u, "资源包", pk, EV_PACKS, 1u);
    if (rc == CANOPUS_UI_OK) rc = add_action(ctx, tree, 8u, "立即重载", "换包后点一下", EV_RELOAD, 1u);
    if (rc == CANOPUS_UI_OK) {
        sw.struct_size = (uint32_t)sizeof(sw);
        sw.label = "卡面替换"; sw.label_len = slen(sw.label);
        sw.detail = "关掉即回原厂"; sw.detail_len = slen(sw.detail);
        sw.event_id = EV_TOGGLE; sw.checked = s_enabled ? 1u : 0u; sw.enabled = 1u;
        rc = ctx->ui->switch_row(tree, 7u, &sw);
    }
    if (rc == CANOPUS_UI_OK && !minimal) {
        if (rc == CANOPUS_UI_OK) {
            int rem = (ctx->connect && ctx->connect->remote_listening) ? ctx->connect->remote_listening(ctx) : 0;
            rc = add_status(ctx, tree, 5u, "手机助手", s_imp_active ? "正在接收资源包…" : (rem > 0 ? "已连接，可导入" : "未连接"));
        }
    }
    if (rc == CANOPUS_UI_OK) rc = ctx->ui->end(tree);   /* section */
    if (rc == CANOPUS_UI_OK) rc = ctx->ui->end(tree);   /* page */
    if (rc == CANOPUS_UI_OK) return ctx->ui->tree_commit(tree);
    ctx->ui->tree_abort(tree);
    return rc;
}

/* 资源包列表页：列出 themes/ 下已导入的包，点谁用谁 */
static int32_t render_packs_page(const struct canopus_context_v1 *ctx,
                                struct canopus_ui_context_v1 *ui)
{
    struct canopus_ui_tree_v1 *tree = 0;
    struct canopus_ui_navigation_page_props_v1 page;
    struct canopus_ui_section_props_v1 sec;
    uint32_t i;
    int32_t rc;

    scan_packs(ctx);
    rc = ctx->ui->tree_begin(ui, &tree);
    if (rc != CANOPUS_UI_OK || !tree) return rc != CANOPUS_UI_OK ? rc : -1;

    page.struct_size = (uint32_t)sizeof(page);
    page.title = "资源包"; page.title_len = (uint32_t)slen(page.title);
    rc = ctx->ui->navigation_page(tree, 1u, &page);
    if (rc == CANOPUS_UI_OK) {
        const char *st = s_pk_cnt ? "已导入" : "还没有资源包";
        sec.struct_size = (uint32_t)sizeof(sec); sec.title = st; sec.title_len = slen(st);
        rc = ctx->ui->section(tree, 2u, &sec);
    }

    for (i = 0u; i < s_pk_cnt && rc == CANOPUS_UI_OK; i++) {
        char det[48], num[12];
        int active = seq(s_pks[i].id, s_pack_id);
        num[0] = '\0';
        u32str(num, s_pks[i].n);
        det[0] = '\0';
        sappend(det, num);
        sappend(det, " 张");
        if (active) sappend(det, " · 使用中");
        rc = add_action(ctx, tree, EV_PICK_BASE + i, s_pks[i].name, det, EV_PICK_BASE + i, 1u);
    }
    if (rc == CANOPUS_UI_OK && s_pk_cnt == 0u) {
        rc = add_status(ctx, tree, 90u, "提示", "用手机助手导入 .bpack");
    }
    if (rc == CANOPUS_UI_OK && s_pack_id[0] != '\0') {
        char det[56];
        det[0] = '\0';
        sappend(det, s_del_armed ? "再点一次就删掉 " : "删掉 ");
        sappend(det, s_pack_name[0] != '\0' ? s_pack_name : s_pack_id);
        rc = add_action(ctx, tree, 93u, s_del_armed ? "确认卸载？" : "卸载当前包", det, EV_DEL, 1u);
    }
    if (rc == CANOPUS_UI_OK) rc = add_action(ctx, tree, 91u, "系统原图", "恢复原厂卡面", EV_STOCK, 1u);
    if (rc == CANOPUS_UI_OK) rc = add_action(ctx, tree, 92u, "返回", "回主页面", EV_BACK, 1u);
    if (rc == CANOPUS_UI_OK) rc = ctx->ui->end(tree);   /* section */
    if (rc == CANOPUS_UI_OK) rc = ctx->ui->end(tree);   /* page */
    if (rc == CANOPUS_UI_OK) return ctx->ui->tree_commit(tree);
    ctx->ui->tree_abort(tree);
    return rc;
}

static int32_t render(const struct canopus_context_v1 *ctx, struct canopus_ui_context_v1 *ui)
{
    if (s_page == 1u) return render_packs_page(ctx, ui);
    {
        int32_t rc = render_main_page(ctx, ui, 0);
        if (rc == CANOPUS_UI_OK) return rc;
        return render_main_page(ctx, ui, 1);
    }
}

static int32_t on_open(const struct canopus_context_v1 *ctx,
                       struct canopus_ui_context_v1 *ui, void *user_data)
{
    (void)user_data;
    s_ctx = ctx; s_ui = ui; s_page = 0u;
    (void)load_pack(ctx);
    return render(ctx, ui);
}

static int32_t on_event(const struct canopus_context_v1 *ctx,
                        struct canopus_ui_context_v1 *ui,
                        const struct canopus_ui_event_v1 *event, void *user_data)
{
    (void)user_data;
    s_ctx = ctx; s_ui = ui;
    if (!event) return CANOPUS_UI_OK;
    if (event->type != CANOPUS_UI_EVENT_ACTIVATE &&
        event->type != CANOPUS_UI_EVENT_VALUE_CHANGED) return CANOPUS_UI_OK;

    if (event->event_id == EV_TOGGLE) {
        s_enabled = s_enabled ? 0u : 1u;
        s_msg[0] = '\0';
        if (ctx->kv && ctx->kv->set_bool) (void)ctx->kv->set_bool(ctx, "enabled", s_enabled ? 1 : 0);
        sync_state(ctx);
        if (s_enabled && count_ready() == 0u)
            sset(s_msg, sizeof(s_msg), "还没安装卡面资源包");
        return render(ctx, ui);
    }
    if (event->event_id == EV_PACKS) {
        s_msg[0] = '\0';
        s_del_armed = 0u;
        s_page = 1u;
        scan_packs(ctx);
        return render(ctx, ui);
    }
    if (event->event_id >= EV_PICK_BASE && event->event_id < EV_PICK_BASE + MAX_PACKS) {
        uint32_t idx = event->event_id - EV_PICK_BASE;
        if (idx < s_pk_cnt) {
            use_pack(ctx, s_pks[idx].id);
            s_page = 0u;
            s_del_armed = 0u;
            s_msg[0] = '\0';
            return render(ctx, ui);   /* 回主页面，状态行会显示新包的张数 */
        }
        return CANOPUS_UI_OK;
    }
    if (event->event_id == EV_DEL) {
        if (!s_del_armed) {              /* 第一下只上膛，防误触 */
            s_del_armed = 1u;
            s_msg[0] = '\0';
            return render(ctx, ui);
        }
        s_del_armed = 0u;
        if (s_pack_id[0] == '\0') {
            s_msg[0] = '\0';
            return render(ctx, ui);
        }
        {
            int n = pack_del(ctx, s_pack_id);
            if (ctx->fs && ctx->fs->remove) (void)ctx->fs->remove(ctx, ACTIVE_F);
            s_ready_mask = 0u;
            s_pack_id[0] = '\0';
            s_pack_name[0] = '\0';
            s_pack_n = 0u;
            s_armed = 0u;
            hook_off(ctx);
            scan_packs(ctx);
            s_page = 1u;
            sset(s_msg, sizeof(s_msg), n > 0 ? "已卸载 · 已回原厂卡面" : "没找到可删的文件");
        }
        return render(ctx, ui);
    }
    if (event->event_id == EV_STOCK) {
        use_pack(ctx, "");
        s_page = 0u;
        s_msg[0] = '\0';
        return render(ctx, ui);
    }
    if (event->event_id == EV_BACK) {
        s_page = 0u;
        s_del_armed = 0u;
        s_msg[0] = '\0';
        return render(ctx, ui);
    }
    if (event->event_id == EV_RELOAD) {
        s_msg[0] = '\0';
        hook_off(ctx);
        sync_state(ctx);
        if (count_ready() == 0u) sset(s_msg, sizeof(s_msg), "没找到可用卡面，请先装资源包");
        else if (!s_armed) sset(s_msg, sizeof(s_msg), "接管失败，见上方提示");
        else sset(s_msg, sizeof(s_msg), "重载完成 · 模块已响应");
        return render(ctx, ui);
    }
    return CANOPUS_UI_ERR_ARGUMENT;
}

static int32_t on_back(const struct canopus_context_v1 *ctx,
                       struct canopus_ui_context_v1 *ui, void *user_data)
{
    (void)ui; (void)user_data;
    if (s_page == 1u) {
        s_page = 0u;
        s_msg[0] = '\0';
        (void)render(ctx, ui);   /* 就地换回主页面 */
        return 0;
    }
    return 1; /* 根页面：关闭界面 */
}

static void on_close(const struct canopus_context_v1 *ctx, void *user_data)
{
    (void)ctx; (void)user_data;
    s_ui = 0;
}

static int32_t on_resume(const struct canopus_context_v1 *ctx,
                         struct canopus_ui_context_v1 *ui, uint32_t route, void *user_data)
{
    (void)user_data;
    (void)route;
    s_ctx = ctx; s_ui = ui;   /* 单页契约：任何 resume 都只重建当前内容 */
    (void)load_pack(ctx);
    return render(ctx, ui);
}

static void on_pause(const struct canopus_context_v1 *ctx, uint32_t route, void *user_data)
{
    (void)ctx; (void)route; (void)user_data;
    s_ui = 0;
}

static const struct canopus_ui_entry_v1 s_entry = {
    sizeof(struct canopus_ui_entry_v1), "BandKit 卡包",
    on_open, on_event, on_back, on_close, 0, 0u, on_resume, on_pause,
};

/* ------------------------------- 生命周期 ------------------------------- */

static int32_t on_prepare(const struct canopus_context_v1 *ctx)
{
    s_hook_id = -1;
    s_armed = 0u;
    s_ready_mask = 0u;
    s_driver = 0;
    s_orig = 0;
    s_msg[0] = '\0';
    s_pack_id[0] = '\0';
    s_pack_name[0] = '\0';
    s_del_armed = 0u;
    s_imp_fd = -1;
    s_imp_active = 0u;
    s_imp_idx = 0u;
    s_imp_ok = 0u;
    s_hits = 0u;
    s_last_bin[0] = '\0';
    s_imp_id[0] = '\0';
    s_imp_name[0] = '\0';
    s_enabled = 1u;
    if (ctx && ctx->kv && ctx->kv->get_bool)
        s_enabled = ctx->kv->get_bool(ctx, "enabled", 1) ? 1u : 0u;
    return 0;
}

/* 启动器图标：模块自带 117×117 ARGB8888，激活时写到自己的目录里给固件读 */
#define ICON_F "/data/bandkit_pack/icon.bin"
extern const uint8_t bp_icon_bin[];
extern const uint32_t bp_icon_len;

static const char *ensure_icon(const struct canopus_context_v1 *ctx)
{
    if (!ctx || !ctx->fs || !ctx->fs->write_all) return 0;
    if (ctx->fs->mkdir) (void)ctx->fs->mkdir(ctx, "/data/bandkit_pack");
    if (img_ok(ctx, ICON_F, 117u, 117u)) return ICON_F;
    if (ctx->fs->write_all(ctx, ICON_F, bp_icon_bin, bp_icon_len) < 0) return 0;
    return ICON_F;
}

/* 启动器入口：让模块像普通应用一样出现在系统应用列表里，点开就是同一套托管 UI */
static const struct canopus_app_entry_v1 s_app_entry = {
    (uint32_t)sizeof(struct canopus_app_entry_v1),
    "卡包",      /* 图标下的名字，UTF-8 */
    0,           /* icon：先用 Canopus 默认图标 */
    0,           /* pages：NULL */
    0u           /* page_count：0 = 托管 UI 入口 */
};

static void register_launcher(const struct canopus_context_v1 *ctx)
{
    int32_t id;
    if (!ctx || !ctx->ui || !ctx->launcher || !ctx->launcher->register_app) return;
    if (!canopus_services_has(ctx, CANOPUS_SVC_LAUNCHER, 1)) return;
    {
        struct canopus_app_entry_v1 entry = s_app_entry;
        const char *icon = ensure_icon(ctx);
        if (icon) entry.icon = icon;
        id = ctx->launcher->register_app(ctx, &entry);
    }
    if (id < 0 && id != CANOPUS_SVC_ERR_BUSY) return;   /* 已登记过或本轮不支持，忽略 */
    if (id > 0)
        sset(s_msg, sizeof(s_msg), "已加入应用列表");
}

static int32_t on_activate(const struct canopus_context_v1 *ctx)
{
    s_ctx = ctx;
    s_msg[0] = '\0';
    if (!ctx) return -1;
    if (ctx->connect && ctx->connect->listen)
        (void)ctx->connect->listen(ctx, on_connect, 0);
    sync_state(ctx);
    if (s_enabled && count_ready() == 0u) sset(s_msg, sizeof(s_msg), "还没安装卡面资源包");
    if (ctx->ui) (void)ctx->ui->set_entry(ctx, &s_entry);
    register_launcher(ctx);   /* 必须在 set_entry 之后：托管入口要求先登记页面 */
    return 0;
}

static int32_t on_deactivate(const struct canopus_context_v1 *ctx)
{
    imp_abort(ctx);
    if (ctx && ctx->connect && ctx->connect->listen) (void)ctx->connect->listen(ctx, 0, 0);
    hook_off(ctx);
    s_ui = 0;
    if (ctx && ctx->ui) (void)ctx->ui->set_entry(ctx, 0);
    s_ctx = 0;
    return 0;
}

static int32_t on_stop(const struct canopus_context_v1 *ctx)
{
    return on_deactivate(ctx);
}

static int32_t on_query(struct canopus_status_writer_v1 *writer)
{
    (void)writer;
    return 0;
}

static const struct canopus_module_descriptor_v1 s_descriptor = {
    sizeof(struct canopus_module_descriptor_v1), CANOPUS_ABI_MAJOR, CANOPUS_ABI_MINOR,
    0u, MOD_ID, MOD_VER, "", CANOPUS_TARGET_ID,
    on_prepare, on_activate, on_deactivate, on_stop, on_query, 0, 0,
};

CANOPUS_MODULE_ENTRY(s_descriptor)
