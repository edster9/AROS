/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: MirageMark3D: how fast this machine draws with OpenGL, one number for
          each kind of drawing. Its sister MirageMark does the same in 2D.

    MirageMark3D [QUIT] [QUICK] [TEST number]

    Everything is drawn with OpenGL 1.x, and one test with a shader, into a
    picture of a fixed size. Every test runs for two seconds (QUICK: half a
    second) and always draws the same things. The score is relative to `first`:
    100 = the Mirage 2000 when its CPU drew every pixel (Mesa's softpipe). The
    total is the geometric mean, so that no test counts more than another.

    The results are shown in a window, and written to the shell; started from
    its icon: to RAM:MirageMark3D.txt. QUIT ends by itself. TEST runs only that
    test, and leaves what it drew in the window.
*/

#define GL_GLEXT_PROTOTYPES

#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/timer.h>

#include <devices/timer.h>
#include <intuition/intuition.h>

#include <GL/gla.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VERSION "1"
const TEXT version[] = "$VER: MirageMark3D " VERSION ".0 (31.12.2026)";

#define W       320             /* the picture */
#define H       240
#define PLACES  1024            /* random places, the same ones every time */
#define TEX     128             /* the textures' size */
#define RINGS   24              /* the object: a ring (torus) of 24 x 16 x 2 triangles */
#define SIDES   16

struct Device *TimerBase;

static struct Screen *scr;
static struct Window *win;
static GLAContext gl;
static float rx[PLACES], ry[PLACES];
static ULONG picture[TEX * TEX];
static GLuint textures[2];      /* [0] stays as it is, [1] is sent again and again */
static GLuint program, shaders[2];
static GLint light_at;

static PFNGLCREATESHADERPROC p_CreateShader;
static PFNGLSHADERSOURCEPROC p_ShaderSource;
static PFNGLCOMPILESHADERPROC p_CompileShader;
static PFNGLCREATEPROGRAMPROC p_CreateProgram;
static PFNGLATTACHSHADERPROC p_AttachShader;
static PFNGLLINKPROGRAMPROC p_LinkProgram;
static PFNGLGETPROGRAMIVPROC p_GetProgramiv;
static PFNGLUSEPROGRAMPROC p_UseProgram;
static PFNGLDELETESHADERPROC p_DeleteShader;
static PFNGLDELETEPROGRAMPROC p_DeleteProgram;
static PFNGLGETUNIFORMLOCATIONPROC p_GetUniformLocation;
static PFNGLUNIFORM3FPROC p_Uniform3f;

/* A place where something w x h fits: it only depends on i */
#define PX(i, w) (rx[(i) % PLACES] * (W - (w)))
#define PY(i, h) (ry[(i) % PLACES] * (H - (h)))

/* ----------------------------------------------- how a test wants the picture */

/* Pixels: (0, 0) is the lower left corner */
static void flat(void)
{
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glShadeModel(GL_FLAT);
    if (p_UseProgram)
        p_UseProgram(0);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, W, 0, H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

static void shaded(void)
{
    flat();
    glShadeModel(GL_SMOOTH);
}

static void deep(void)
{
    shaded();
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
}

static void textured(void)
{
    flat();
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

static void smooth(void)
{
    textured();
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

static void glass(void)
{
    shaded();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

static void upload(void)
{
    textured();
    glBindTexture(GL_TEXTURE_2D, textures[1]);
}

static void shader(void)
{
    flat();
    p_UseProgram(program);
}

/* A world seen from in front, one lamp */
static void world(void)
{
    static const GLfloat lamp[] = { 3, 4, 5, 0 }, white[] = { 1, 1, 1, 1 }, dim[] = { 0.2, 0.2, 0.25, 1 };

    smooth();
    glShadeModel(GL_SMOOTH);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_CULL_FACE);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glLightfv(GL_LIGHT0, GL_POSITION, lamp);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, white);
    glLightfv(GL_LIGHT0, GL_AMBIENT, dim);
    glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, white);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-(double)W / H, (double)W / H, -1, 1, 2.5, 20);
    glMatrixMode(GL_MODELVIEW);
}

/* The same, but the object is so far away that its pixels hardly count */
static void far_world(void)
{
    world();
    glDisable(GL_TEXTURE_2D);
}

/* ------------------------------------------------------------------ the tests */

static void color(ULONG i, float a)
{
    glColor4f((i & 1) ? 1 : 0.3, (i & 2) ? 1 : 0.3, (i & 4) ? 1 : 0.3, a);
}

static void clear_picture(ULONG i)
{
    glClearColor((i & 3) / 4.0, (i & 7) / 8.0, 0.5, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

/* Half a rectangle of w x h: one triangle */
static void half(ULONG i, float w, float h, float z)
{
    float x = PX(i, w), y = PY(i, h);

    glBegin(GL_TRIANGLES);
    glVertex3f(x, y, z);
    glVertex3f(x + w, y, z);
    glVertex3f(x, y + h, z);
    glEnd();
}

static void large(ULONG i)
{
    color(i, 1);
    half(i, 200, 160, 0);
}

static void small(ULONG i)
{
    ULONG n;

    glBegin(GL_TRIANGLES);
    for (n = i * 50; n < i * 50 + 50; n++) {
        float x = PX(n, 8), y = PY(n, 8);

        color(n, 1);
        glVertex2f(x, y);
        glVertex2f(x + 8, y);
        glVertex2f(x, y + 8);
    }
    glEnd();
}

/* Every corner has its own colour, and `z` decides who is in front */
static void gradient(ULONG i, float a, float z)
{
    float x = PX(i, 200), y = PY(i, 160);

    glBegin(GL_TRIANGLES);
    color(i, a);
    glVertex3f(x, y, z);
    color(i + 2, a);
    glVertex3f(x + 200, y, z);
    color(i + 5, a);
    glVertex3f(x, y + 160, -z);
    glEnd();
}

static void gradients(ULONG i)
{
    gradient(i, 1, 0);
}

static void depth(ULONG i)
{
    if (!(i & 15))
        glClear(GL_DEPTH_BUFFER_BIT);
    gradient(i, 1, rx[(i * 7) % PLACES] * 2 - 1);
}

static void see_through(ULONG i)
{
    gradient(i, 0.5, 0);
}

static void texture(ULONG i)
{
    float x = PX(i, 200), y = PY(i, 160);

    glBegin(GL_TRIANGLES);
    glTexCoord2f(0, 0);
    glVertex2f(x, y);
    glTexCoord2f(1.5, 0.2);
    glVertex2f(x + 200, y);
    glTexCoord2f(-0.2, 1.2);
    glVertex2f(x, y + 160);
    glEnd();
}

static void send_texture(ULONG i)
{
    picture[i % (TEX * TEX)] ^= 0xFFFFFF;       /* another picture every time */
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, TEX, TEX, GL_RGBA, GL_UNSIGNED_BYTE, picture);
    glBegin(GL_TRIANGLES);                      /* use it, or nobody needs to look at it */
    glTexCoord2f(0, 0);
    glVertex2f(0, 0);
    glTexCoord2f(1, 0);
    glVertex2f(8, 0);
    glTexCoord2f(0, 1);
    glVertex2f(0, 8);
    glEnd();
}

static void shader_light(ULONG i)
{
    p_Uniform3f(light_at, PX(i, 1), PY(i, 1), 40);
    half(i, 200, 160, 0);
}

static void ring(void)
{
    static float co[RINGS > SIDES ? RINGS + 1 : SIDES + 1][2], si[RINGS > SIDES ? RINGS + 1 : SIDES + 1][2];
    static BOOL known;
    int a, b, k;

    if (!known) {
        for (a = 0; a <= RINGS; a++) {
            co[a][0] = cos(a * 2 * M_PI / RINGS);
            si[a][0] = sin(a * 2 * M_PI / RINGS);
        }
        for (b = 0; b <= SIDES; b++) {
            co[b][1] = cos(b * 2 * M_PI / SIDES);
            si[b][1] = sin(b * 2 * M_PI / SIDES);
        }
        known = TRUE;
    }
    for (a = 0; a < RINGS; a++) {
        glBegin(GL_TRIANGLE_STRIP);
        for (b = 0; b <= SIDES; b++)
            for (k = 1; k >= 0; k--) {
                float r = 1 + 0.45 * co[b][1], c = co[a + k][0], s = si[a + k][0];

                glNormal3f(c * co[b][1], s * co[b][1], si[b][1]);
                glTexCoord2f((a + k) * 4.0 / RINGS, b * 2.0 / SIDES);
                glVertex3f(c * r, s * r, 0.45 * si[b][1]);
            }
        glEnd();
    }
}

static void turn(ULONG i, float z)
{
    glLoadIdentity();
    glTranslatef(0, 0, z);
    glRotatef(i * 7.0, 1, 0.3, 0);
    glRotatef(i * 4.0, 0, 0.2, 1);
}

static void corners(ULONG i)
{
    turn(i, -19);
    ring();
}

static void show_picture(ULONG i)
{
    glASwapBuffers(gl);
}

/* What a game does: clear, draw the object, show the picture */
static void scene(ULONG i)
{
    glClearColor(0.1, 0.12, 0.25, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    turn(i, -4.6);
    ring();
    glASwapBuffers(gl);
}

/*
 * `amount`: what one call draws, in the test's unit. `batch`: that many calls
 * between two looks at the clock. `first`: the result of the first board, 100
 * points (0: this machine isn't measured yet).
 */
#define HALF    (200 * 160 / 2 / 1e6)

static struct test
{
    const char *name, *unit;
    void (*prepare)(void);
    void (*draw)(ULONG i);
    double amount;
    UWORD batch;
    double first;
    double result;
} tests[] =
{
    { "Clearing the picture",   "Mpixel/s",  flat,      clear_picture, W * H / 1e6,             1, 2.76 },
    { "Large triangles",        "Mpixel/s",  flat,      large,         HALF,                    1, 0.35 },
    { "Small triangles",        "1000/s",    flat,      small,         50e-3,                   1, 0.81 },
    { "Colour gradients",       "Mpixel/s",  shaded,    gradients,     HALF,                    1, 0.33 },
    { "... in front or behind", "Mpixel/s",  deep,      depth,         HALF,                    1, 0.38 },
    { "See-through",            "Mpixel/s",  glass,     see_through,   HALF,                    1, 0.30 },
    { "Textures",               "Mpixel/s",  textured,  texture,       HALF,                    1, 0.20 },
    { "Smooth textures",        "Mpixel/s",  smooth,    texture,       HALF,                    1, 0.17 },
    { "Sending textures",       "Mpixel/s",  upload,    send_texture,  TEX * TEX / 1e6,         1, 1.40 },
    { "A shader's light",       "Mpixel/s",  shader,    shader_light,  HALF,                    1, 0.11 },
    { "Moving and lighting",    "1000 tri/s", far_world, corners,      RINGS * SIDES * 2e-3,    1, 17.02 },
    { "Showing the picture",    "frames/s",  flat,      show_picture,  1,                       1, 94.50 },
    { "A turning ring",         "frames/s",  world,     scene,         1,                       1, 3.62 },
};
#define TESTS   (sizeof(tests) / sizeof(tests[0]))

/* ------------------------------------------------------------- measuring them */

static double seconds(void)
{
    struct EClockVal t;
    ULONG rate = ReadEClock(&t);

    return (t.ev_hi * 4294967296.0 + t.ev_lo) / rate;
}

static void run(struct test *t, double least)
{
    double from, now;
    ULONG i, n;

    t->prepare();
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    /* Once beforehand: the driver translates what it needs for this way of drawing */
    t->draw(0);
    glFinish();
    i = 1;
    from = seconds();
    do {
        for (n = 0; n < t->batch; n++)
            t->draw(i++);
        glFinish();                     /* drawn, not only noted down */
        now = seconds();
    } while (now - from < least);
    t->result = (i - 1) * t->amount / (now - from);
    if (t->draw != scene && t->draw != show_picture)
        glASwapBuffers(gl);             /* so that one sees what it was */
}

static LONG score(struct test *t)
{
    return t->first > 0 ? (LONG)(100 * t->result / t->first + 0.5) : 0;
}

/* ---------------------------------------------------------------- the windows */

static struct Window *open_window(LONG w, LONG h)
{
    LONG l = (scr->Width - w) / 2 - 4, t = (scr->Height - h) / 2 - 8;

    return OpenWindowTags(NULL, WA_PubScreen, (IPTR)scr, WA_Left, l < 0 ? 0 : l, WA_Top, t < 0 ? 0 : t,
        WA_InnerWidth, w, WA_InnerHeight, h, WA_Title, (IPTR)"MirageMark3D " VERSION, WA_DragBar, TRUE,
        WA_CloseGadget, TRUE, WA_DepthGadget, TRUE, WA_Activate, TRUE, WA_SmartRefresh, TRUE,
        WA_IDCMP, IDCMP_CLOSEWINDOW, TAG_DONE);
}

static BOOL make_shader(void)
{
    static const char *source[2] = {
        "varying vec2 at;\n"
        "void main() { at = gl_Vertex.xy; gl_Position = ftransform(); }\n",
        /* a lamp above a surface with small waves: worked out for every pixel */
        "varying vec2 at;\n"
        "uniform vec3 light;\n"
        "void main() {\n"
        "    vec3 to = light - vec3(at, 0.0);\n"
        "    float d = dot(to, to);\n"
        "    vec3 n = normalize(vec3(sin(at.x * 0.2) * 0.3, sin(at.y * 0.2) * 0.3, 1.0));\n"
        "    float l = max(dot(n, to) * inversesqrt(d), 0.0) * 4000.0 / (d + 1000.0);\n"
        "    gl_FragColor = vec4(vec3(0.05, 0.08, 0.15) + l * vec3(1.0, 0.85, 0.6), 1.0);\n"
        "}\n"
    };
    GLint ok = 0;
    int i;

#define GET(n) if (!(p_##n = (void *)glAGetProcAddress((const GLubyte *)"gl" #n))) return FALSE
    GET(CreateShader); GET(ShaderSource); GET(CompileShader); GET(CreateProgram); GET(AttachShader);
    GET(LinkProgram); GET(GetProgramiv); GET(DeleteShader); GET(DeleteProgram);
    GET(GetUniformLocation); GET(Uniform3f); GET(UseProgram);
    program = p_CreateProgram();
    for (i = 0; i < 2; i++) {
        shaders[i] = p_CreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        p_ShaderSource(shaders[i], 1, &source[i], NULL);
        p_CompileShader(shaders[i]);
        p_AttachShader(program, shaders[i]);
    }
    p_LinkProgram(program);
    p_GetProgramiv(program, GL_LINK_STATUS, &ok);
    light_at = p_GetUniformLocation(program, "light");
    return ok;
}

static const char *prepare(void)
{
    struct TagItem tags[] = {
        { GLA_Window, 0 }, { GLA_Left, 0 }, { GLA_Top, 0 }, { GLA_Right, 0 }, { GLA_Bottom, 0 },
        { GLA_DoubleBuf, GL_TRUE }, { GLA_RGBMode, GL_TRUE }, { GLA_NoStencil, GL_TRUE },
        { GLA_NoAccum, GL_TRUE }, { TAG_DONE, 0 }
    };
    ULONG r = 1, x, y;
    int i;

    if (!(scr = LockPubScreen(NULL)) || !(win = open_window(W, H)))
        return "no window";
    if (win->Width < win->BorderLeft + W || win->Height < win->BorderTop + H)
        return "the screen is too small";
    tags[0].ti_Data = (IPTR)win;
    tags[1].ti_Data = win->BorderLeft;
    tags[2].ti_Data = win->BorderTop;
    tags[3].ti_Data = win->BorderRight;
    tags[4].ti_Data = win->BorderBottom;
    if (!(gl = glACreateContext(tags)))
        return "no OpenGL (is there enough memory?)";
    glAMakeCurrent(gl);
    glViewport(0, 0, W, H);
    if (!make_shader())
        return "no shaders";

    for (x = 0; x < PLACES; x++) {
        r = r * 1103515245 + 12345;
        rx[x] = (r >> 16) / 65536.0;
        r = r * 1103515245 + 12345;
        ry[x] = (r >> 16) / 65536.0;
    }
    for (y = 0; y < TEX; y++)
        for (x = 0; x < TEX; x++) {
            UBYTE *p = (UBYTE *)&picture[y * TEX + x];
            BOOL board = ((x ^ y) >> 4) & 1;

            p[0] = board ? 255 : 60 + x; p[1] = board ? 240 - y / 2 : 90; p[2] = board ? 200 : 120 + y; p[3] = 255;
        }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glGenTextures(2, textures);
    for (i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEX, TEX, 0, GL_RGBA, GL_UNSIGNED_BYTE, picture);
    }
    return glGetError() == GL_NO_ERROR ? NULL : "OpenGL reports an error";
}

static void end_gl(void)
{
    if (gl) {
        if (program) {
            p_UseProgram(0);
            p_DeleteProgram(program);
            p_DeleteShader(shaders[0]);
            p_DeleteShader(shaders[1]);
        }
        glDeleteTextures(2, textures);
        glADestroyContext(gl);
    }
    gl = NULL;
    if (win)
        CloseWindow(win);
    win = NULL;
}

/* The close gadget, or Ctrl-C */
static BOOL stopped(BOOL wait)
{
    ULONG port = 1UL << win->UserPort->mp_SigBit, got;
    struct IntuiMessage *m;
    BOOL yes = FALSE;

    do {
        got = wait ? Wait(port | SIGBREAKF_CTRL_C) : SetSignal(0, SIGBREAKF_CTRL_C);
        if (got & SIGBREAKF_CTRL_C)
            yes = TRUE;
        while ((m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            yes |= m->Class == IDCMP_CLOSEWINDOW;
            ReplyMsg((struct Message *)m);
        }
    } while (wait && !yes);
    return yes;
}

static void print(LONG x, LONG y, const char *s)
{
    Move(win->RPort, win->BorderLeft + x, win->BorderTop + y + 6);
    Text(win->RPort, s, strlen(s));
}

static void show(LONG total)
{
    struct TextAttr topaz = { "topaz.font", 8, FS_NORMAL, FPF_ROMFONT };
    struct TextFont *font = OpenFont(&topaz);
    struct RastPort *rp = win->RPort;
    char s[80];
    ULONG n;

    if (font)
        SetFont(rp, font);
    SetABPenDrMd(rp, 1, 0, JAM1);
    print(16, 12, "Test");
    print(216, 12, "Result");
    print(384, 12, "Score (100: the CPU alone)");
    for (n = 0; n < TESTS; n++) {
        struct test *t = &tests[n];
        LONG y = 32 + n * 19, bar = score(t) * 200 / (total > 200 ? 2 * total : 400);

        SetAPen(rp, 1);
        print(16, y, t->name);
        sprintf(s, "%9.2f %s", t->result, t->unit);
        print(200, y, s);
        if (t->first > 0)
            sprintf(s, "%6d", (int)score(t));
        else
            strcpy(s, "     -");        /* nothing to compare it with yet */
        print(368, y, s);
        if (bar > 0) {
            SetAPen(rp, 3);
            RectFill(rp, win->BorderLeft + 432, win->BorderTop + y - 1,
                win->BorderLeft + 432 + (bar > 190 ? 190 : bar), win->BorderTop + y + 8);
        }
    }
    SetAPen(rp, 1);
    sprintf(s, "Total: %d", (int)total);
    print(16, 32 + TESTS * 19 + 12, s);
}

static void line(FILE *f, struct test *t)
{
    fprintf(f, "%-22s | %9.2f | %-10s | %5d\n", t->name, t->result, t->unit, (int)score(t));
}

int main(int argc, char **argv)
{
    struct timerequest *io = NULL;
    struct MsgPort *port = NULL;
    BOOL quit = FALSE, quick = FALSE, stop = FALSE;
    const char *why = "no timer";
    char driver[80] = "";
    double logs = 0;
    LONG total = 0, n, only = 0, rc = RETURN_FAIL, depth = 0;
    FILE *f = stdout;

    for (n = 1; n < argc; n++) {
        quit |= !stricmp(argv[n], "QUIT");
        quick |= !stricmp(argv[n], "QUICK");
        if (!stricmp(argv[n], "TEST") && n + 1 < argc)
            only = atoi(argv[n + 1]);
    }
    if ((port = CreateMsgPort()) && (io = (struct timerequest *)CreateIORequest(port, sizeof(*io))) &&
        !OpenDevice("timer.device", UNIT_MICROHZ, (struct IORequest *)io, 0))
        TimerBase = io->tr_node.io_Device;

    if (TimerBase && !(why = prepare())) {
        double least = quick ? 0.5 : 2.0;

        strncpy(driver, (const char *)glGetString(GL_RENDERER), sizeof(driver) - 1);
        depth = GetBitMapAttr(win->RPort->BitMap, BMA_DEPTH);
        Delay(25);                      /* the programs behind the window finish drawing */
        for (n = 0; n < TESTS && !(stop = stopped(FALSE)); n++) {
            struct test *t = &tests[n];
            char title[80];

            if (only && n + 1 != only)
                continue;
            sprintf(title, "3D: %s (%d of %d)", t->name, (int)n + 1, (int)TESTS);
            SetWindowTitles(win, title, (CONST_STRPTR)-1);
            Delay(5);
            run(t, least);
            if (only) {
                line(f, t);
                if (!quit)
                    stopped(TRUE);
            }
            logs += score(t) ? log(score(t)) : 0;
        }
        rc = stop ? RETURN_WARN : RETURN_OK;
        if (n == TESTS && !only) {
            total = logs > 0 ? (LONG)(exp(logs / TESTS) + 0.5) : 0;
            end_gl();
            if (argc == 0)
                f = fopen("RAM:MirageMark3D.txt", "w");
            if (f) {
                fprintf(f, "MirageMark3D " VERSION ": a picture of %d x %d on a screen of %d x %d, %d bits a pixel%s\n",
                    W, H, scr->Width, scr->Height, (int)depth, quick ? ", QUICK" : "");
                fprintf(f, "Drawn by: %s\n", driver);
                for (n = 0; n < TESTS; n++)
                    line(f, &tests[n]);
                fprintf(f, "%-22s | %9s | %-10s | %5d\n", "Total", "", "", (int)total);
                if (f != stdout)
                    fclose(f);
            }
            if (!quit && (win = open_window(640, 32 + TESTS * 19 + 32))) {
                show(total);
                stopped(TRUE);
            }
        }
    } else if (argc)
        fprintf(stderr, "MirageMark3D: %s\n", why);

    end_gl();
    if (scr)
        UnlockPubScreen(NULL, scr);
    if (TimerBase)
        CloseDevice((struct IORequest *)io);
    if (io)
        DeleteIORequest((struct IORequest *)io);
    if (port)
        DeleteMsgPort(port);
    return rc;
}
