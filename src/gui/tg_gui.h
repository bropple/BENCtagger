/*
 * BENCtagger GUI - theme and widget set
 *
 * Drawn here rather than taken from a toolkit, for the same reason BENCsynth
 * and BENCmouth draw their own: the BENCO look is flat fills, thin dim borders
 * and small radii, which is what an immediate-mode renderer produces by
 * default, and a native widget set would have to be argued out of its
 * scrollbars, focus rings and animations at every step. This is BENCsnip's set,
 * with a text field that takes any language.
 *
 * Every colour here comes from the BENCO style guide and nowhere else.
 */

#ifndef TG_GUI_H
#define TG_GUI_H

#include "raylib.h"

#include <string>

/* ------------------------------------------------------------------ *
 * Palette
 * ------------------------------------------------------------------ */

extern Color TG_BG;        /* window background, a green-tinted near-black */
extern Color TG_WELL;      /* the recess a panel sits in                   */
extern Color TG_PANEL;     /* a panel's face                               */
extern Color TG_PANEL_HI;  /* its header, and a hovered control            */
extern Color TG_BORDER;    /* 1px, dim, never decorative                   */
extern Color TG_TEXT;      /* phosphor - the screen-glow green, not white  */
extern Color TG_DIM;       /* labels, captions, anything secondary         */
extern Color TG_ACCENT;    /* the brand green: fills, active states        */
extern Color TG_EDGE;      /* pressed states and outlines                  */
extern Color TG_ALERT;     /* errors, the record dot, S. Tarr's stripe     */
extern Color TG_AMBER;     /* warnings, the playhead                       */
extern Color TG_STAR;      /* S. Tarr                                      */
extern Color TG_STAR_EDGE;
extern Color TG_VISOR;

extern Color TG_TIP;

#define TG_RADIUS 3
#define TG_PAD    8

/* Terminus is a bitmap design: crisp at its native sizes, mush between them.
 * These are native sizes and the font is loaded with point filtering to keep
 * it that way. */
enum {
    TG_F_TINY = 12,   /* labels and facts      */
    TG_F_SMALL = 16,  /* buttons, panel titles               */
    TG_F_BODY = 20,   /* the status line                     */
    TG_F_TITLE = 28   /* the wordmark                        */
};

/* ------------------------------------------------------------------ *
 * State
 * ------------------------------------------------------------------ */

typedef struct tg_ui {
    Font tiny, small, body, title;
    int loaded;

    /* Which control has the mouse, by caller-chosen id. One at a time, so a
     * drag that wanders off its own rectangle keeps going - which is what
     * selecting text is, most of the time. Zero is nobody. */
    int active;
    float grabX, grabY;   /* pointer where the drag started */
    float grabV;          /* the control's value then       */

    /* Double-click detection. */
    int lastId;
    double lastClick;

    /* A menu drawn over the layout has to draw after everything it covers and
     * take the mouse away from what is underneath. Immediate mode gives
     * neither for free, so the menu publishes its rectangle here as it is
     * declared, widgets called later ignore a mouse inside it, and the
     * drawing is deferred to tg_ui_overlay. */
    int menuOpen;
    Rectangle menuRect;
    const char **menuItems;
    int menuCount;
    int menuHover;
    int menuTag;
    int menuFresh;        /* set on the frame it opens - see tg_menu_take */

    /* Which text field has the keyboard, by caller-chosen id. While it is
     * set, the window stops feeding keystrokes to the shortcuts - otherwise
     * typing a title with a shortcut in it also does the shortcut. */
    int focus;
    int caret;

    /* The other end of a selection. Equal to caret when nothing is selected,
     * which is the state everything else tests for. */
    int anchor;

    /* Set while the pointer is sweeping out a selection, so the field keeps
     * following the mouse until it is let go - including outside the box. */
    int fieldDrag;

    /* How far the focused field's text is scrolled to the left, in pixels.
     * Kept between frames so the text moves only when the caret would
     * otherwise leave the box. */
    float fieldScroll;

    /* When the caret last did anything. It stops blinking for a moment
     * afterwards: a caret that happens to be in its dark half while somebody
     * is arrowing along a path is a caret they have to stop and wait for. */
    double caretLive;

    /* Set by the caller around controls that must not take the mouse this
     * frame - anything under a modal. */
    int suppress;

    /* One line of help, published by whatever the pointer is over and drawn
     * at the bottom of the window. Cleared every frame. */
    char tip[160];

    /* And the pointer itself. Panes ask for a shape; the window sets it once
     * at the end of the frame. Asking raylib directly from each pane means
     * whichever drew last wins, which is a cursor that flickers between two
     * shapes depending on paint order. */
    int cursor;

} tg_ui;

void tg_ui_init(tg_ui *ui);
void tg_ui_free(tg_ui *ui);
void tg_ui_frame(tg_ui *ui);       /* call once at the top of each frame */
void tg_ui_overlay(tg_ui *ui);     /* call last: menus draw here         */

int tg_ui_blocked(const tg_ui *ui);
int tg_double_click(tg_ui *ui, int id);
void tg_tip(tg_ui *ui, const char *fmt, ...);

/* What the pointer should look like here. The most specific request in a
 * frame wins: a resize beats a move beats a hand beats the arrow, because
 * they are asked for in that order by things that overlap. */
void tg_cursor(tg_ui *ui, int shape);


/* ------------------------------------------------------------------ *
 * Text
 * ------------------------------------------------------------------ */

void tg_text(const tg_ui *ui, int size, const char *s, float x, float y, Color c);
void tg_text_spaced(const tg_ui *ui, int size, const char *s, float x, float y, Color c);
void tg_text_center(const tg_ui *ui, int size, const char *s, float cx, float y, Color c);
float tg_measure(const tg_ui *ui, int size, const char *s, float spacing);
/* As much of `s` as fits in `w`, ellipsised with a leading "..." - the end of
 * a filename tells you more than the start of one. */
void tg_text_clip(const tg_ui *ui, int size, const char *s, float x, float y,
                  float w, Color c);

/* ------------------------------------------------------------------ *
 * Chrome
 * ------------------------------------------------------------------ */

void tg_panel(Rectangle r, Color fill, Color border);
void tg_divider(float x, float y, float w);

int tg_button(tg_ui *ui, int id, Rectangle r, const char *label, int enabled);
int tg_button_lit(tg_ui *ui, int id, Rectangle r, const char *label, int lit);

/* A control drawn as a glyph rather than a word: the transport, the tools,
 * the per-track switches. Everything in one enum so a caller never has to
 * know how any of them are drawn. */
typedef enum {
    TG_I_PLAY, TG_I_PAUSE, TG_I_STOP, TG_I_START, TG_I_END, TG_I_PREV, TG_I_NEXT,
    TG_I_SPLIT, TG_I_TRASH, TG_I_PLUS, TG_I_MINUS, TG_I_FOLDER, TG_I_SAVE,
    TG_I_EXPORT, TG_I_UNDO, TG_I_REDO, TG_I_EYE, TG_I_EYE_OFF, TG_I_SPEAKER,
    TG_I_MUTE, TG_I_LOCK, TG_I_UNLOCK, TG_I_ZOOM_IN, TG_I_ZOOM_OUT, TG_I_FIT,
    TG_I_LINK, TG_I_UNLINK, TG_I_INFO, TG_I_X, TG_I_CHECK, TG_I_SNAP,
    TG_I_UP, TG_I_DOWN, TG_I_CROP, TG_I_LOOP, TG_I_TEXT, TG_I_HELP, TG_I_LEFT,
    TG_I_RIGHT,
    TG_I_COUNT
} tg_icon;

/* A filled triangle whichever way round its points are given.
 *
 * raylib culls one winding, and on screen - where y runs downwards - the
 * visible one is the order that comes out negative. Getting it wrong draws
 * nothing at all, silently, which is a bad way to spend an evening, so every
 * triangle in this program goes through here and it sorts the points itself. */
void tg_triangle(Vector2 a, Vector2 b, Vector2 c, Color col);

void tg_draw_icon(tg_icon which, Rectangle r, Color c);
/* Called by the window at the end of the frame: sets the system cursor. */
void tg_cursor_apply(tg_ui *ui);

int tg_icon_button(tg_ui *ui, int id, Rectangle r, tg_icon which, int enabled,
                   int lit, const char *tip);

/* Off/on, filled when on. */
int tg_toggle(tg_ui *ui, int id, Rectangle r, const char *label, int on);

/* Put the keyboard in a field with everything in it selected, which is what
 * arriving by Tab does. */
void tg_field_focus(tg_ui *ui, int id, const std::string &text);

/* A line of UTF-8 the user types. Returns nonzero when it changed. With
 * keepEnd, a field that is not being typed in shows the end of what does not
 * fit rather than the start: for a path, that is the filename. */
int tg_field(tg_ui *ui, int id, Rectangle r, std::string &text, const char *hint,
             int keepEnd = 0);

/* The same for text with line breaks in it, wrapped to the box. The caller
 * keeps how far down it is scrolled. */
int tg_area(tg_ui *ui, int id, Rectangle r, std::string &text, const char *hint, float *scroll);

void tg_progress(Rectangle r, float frac, Color fill);

/* ------------------------------------------------------------------ *
 * Menu
 * ------------------------------------------------------------------ */

void tg_menu_open(tg_ui *ui, Vector2 at, const char **items, int count, int tag);
void tg_menu_close(tg_ui *ui);
/* The index chosen this frame, or -1. Call before tg_ui_overlay. */
int tg_menu_take(tg_ui *ui, int *tag);

/* ------------------------------------------------------------------ *
 * S. Tarr
 *
 * The mascot, drawn rather than loaded: a five-pointed star with a visor, from
 * the roster SVG. Drawn because a vector shape this simple is fewer lines than
 * the code to find, load and scale a file, and it stays crisp at whatever size
 * the window happens to be.
 * ------------------------------------------------------------------ */

/* The program's icon is separate artwork, in assets/icon. */
void tg_star(Vector2 center, float radius, float rotation);

#endif /* TG_GUI_H */
