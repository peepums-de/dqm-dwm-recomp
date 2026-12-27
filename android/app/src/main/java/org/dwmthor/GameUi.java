package org.dwmthor;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RecordingCanvas;
import android.graphics.RectF;
import android.graphics.RenderNode;
import android.os.Build;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

// The lower screen drawn the way the game draws its menus: its own font and window tiles, read from
// the ROM by the native side (src/app/avatar.c, ui_tiles), in its two menu colours, every Game Boy
// pixel S x S screen pixels. A Page is a list of things placed in Game Boy pixels (windows, dividers,
// text, sprites, pictures and the places you can tap); a TileView draws one.
final class GameUi {
    static final int S = 4;                 // screen pixels per Game Boy pixel
    static final int TILE = 8;              // one character, one tile

    // a font code or window tile written into a String:  + font code,  + window tile
    static final String LV = "", EX = "", MALE = "", FEMALE = "", STAR = "";
    static final String CURSOR = "", CURSOR_OPEN = "";
    static String emblem(int family) { return String.valueOf((char) (0xE010 + Math.max(0, Math.min(9, family)))); }

    private static final int ATLAS_W = 128, ATLAS_H = 152;     // avatar.h's UI_TILES_W/H
    private static final int WINDOW_TILE = 256 - 0xd0;         // window tile $d0 is atlas cell 256

    // the menu's colours, from nativeUiPalette (cream, the emblems' orange, black)
    static int cream = 0xffffffd6, orange = 0xffde8400, black = 0xff000000;
    private static Bitmap atlas;
    private static byte[] tiles;
    private static int[] palette;
    private static final int[] asked = new int[4];     // (the panel asks five times a second: no new array each time)
    static int epoch;                       // counts the times the tiles' colours changed (a TileView's recording)

    // Reads the tiles (once) and the colours (they follow the screen filter). True when the picture
    // changed and pages need drawing again.
    static boolean load() {
        try {
            if (tiles == null) tiles = DwmActivity.nativeUiTiles();
            if (!DwmActivity.nativeUiPaletteInto(asked)) return false;
        } catch (UnsatisfiedLinkError e) {
            return false;
        }
        if (tiles == null || tiles.length < ATLAS_W * ATLAS_H) return false;
        if (atlas != null && Arrays.equals(asked, palette)) return false;
        int[] pal = asked.clone();
        palette = pal;
        epoch++;
        cream = 0xff000000 | pal[1];
        orange = 0xff000000 | pal[2];
        black = 0xff000000 | pal[3];
        // colour 1 is the window's own background: leave it out, so letters go over anything
        int[] argb = {0xff000000 | pal[0], 0, orange, black};
        int[] px = new int[ATLAS_W * ATLAS_H];
        for (int i = 0; i < px.length; i++) px[i] = argb[tiles[i] & 3];
        atlas = Bitmap.createBitmap(px, ATLAS_W, ATLAS_H, Bitmap.Config.ARGB_8888);
        // the same in reverse, cream letters for a highlighted line on black
        int[] inv = {black, 0, orange, cream};
        for (int i = 0; i < px.length; i++) px[i] = inv[tiles[i] & 3];
        atlasInverse = Bitmap.createBitmap(px, ATLAS_W, ATLAS_H, Bitmap.Config.ARGB_8888);
        return true;
    }

    private static Bitmap atlasInverse;

    static boolean ready() { return atlas != null; }

    // the atlas cell of a character, or -1 for a blank
    static int cell(char ch) {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'A' && ch <= 'Z') return 0x24 + ch - 'A';
        if (ch >= 'a' && ch <= 'z') return 0x3e + ch - 'a';
        if (ch >= 0xE000 && ch <= 0xE0FF) return ch - 0xE000;
        if (ch >= 0xE1D0 && ch <= 0xE1FF) return ch - 0xE100 + WINDOW_TILE;
        switch (ch) {
            case '\'': return 0x5c;
            case ',': return 0x5e;
            case '.': return 0x5f;
            case ';': return 0x60;
            case '!': return 0x63;
            case '?': return 0x64;
            case '"': return 0x65;
            case '[': return 0x96;
            case ']': return 0x97;
            case '·': return 0x9b;
            case '-': return 0x9c;
            case '~': return 0x9d;
            case '/': return 0x9e;
            case '*': return 0x9f;
            case '(': return 0xa0;
            case ')': return 0xa1;
            case '+': return 0xa2;
            case ':': return 0xa3;
            case '…': return 0xa4;
            case '♂': return 0xa7;
            case '♀': return 0xa8;
            case '↑': return 0xa9;
            case '★': return 0xac;
            case '↓': return 0xad;
            case '←': return 0xae;
            case '→': return 0xaf;
            case '&': return 0xb6;
            case '▶': return 0xe8 + WINDOW_TILE;
            case '▷': return 0xe9 + WINDOW_TILE;
            default: return -1;
        }
    }

    // text split into lines of at most `width` characters, at spaces where it can
    static List<String> wrap(String text, int width) {
        List<String> out = new ArrayList<>();
        for (String para : text.split("\n", -1)) {
            String rest = para;
            while (rest.length() > width) {
                int cut = rest.lastIndexOf(' ', width);
                if (cut <= 0) cut = width;
                out.add(rest.substring(0, cut).trim());
                rest = rest.substring(cut).trim();
            }
            out.add(rest);
        }
        return out;
    }

    static String pad(int v, int width) {
        String s = Integer.toString(v);
        StringBuilder b = new StringBuilder();
        for (int i = s.length(); i < width; i++) b.append(' ');
        return b.append(s).toString();
    }

    // --- a page ------------------------------------------------------------------------------------

    interface Op { void draw(Canvas c, Draw d); }

    // an Op that draws by Draw.frame: the only kind a step of the sprites changes
    interface Moving extends Op { }

    // what an Op draws with: where the page's (0,0) is on the view, and the sprites' frame
    static final class Draw {
        final Paint paint = new Paint();
        final Rect src = new Rect();
        final RectF dst = new RectF();
        float ox, oy;
        int frame;
        boolean inverse;            // letters from the reversed tiles

        Draw() { paint.setFilterBitmap(false); }

        // one atlas cell, or the part of it from (sx, sy) of size (w, h), at Game Boy pixel (x, y)
        void cell(Canvas c, int cell, int x, int y, int sx, int sy, int w, int h) {
            Bitmap a = inverse ? atlasInverse : atlas;
            if (cell < 0 || a == null) return;
            int ax = (cell % 16) * TILE + sx, ay = (cell / 16) * TILE + sy;
            src.set(ax, ay, ax + w, ay + h);
            dst.set(ox + x * S, oy + y * S, ox + (x + w) * S, oy + (y + h) * S);
            c.drawBitmap(a, src, dst, paint);
        }

        void cell(Canvas c, int cell, int x, int y) { cell(c, cell, x, y, 0, 0, TILE, TILE); }

        void rect(Canvas c, float x, float y, float w, float h, int color) {
            paint.setColor(color);
            c.drawRect(ox + x * S, oy + y * S, ox + (x + w) * S, oy + (y + h) * S, paint);
        }

        void bitmap(Canvas c, Bitmap b, float x, float y, float w, float h, boolean smooth) {
            if (b == null) return;
            paint.setFilterBitmap(smooth);
            dst.set(ox + x * S, oy + y * S, ox + (x + w) * S, oy + (y + h) * S);
            c.drawBitmap(b, null, dst, paint);
            paint.setFilterBitmap(false);
        }
    }

    static final class Tap {
        final int x, y, w, h;
        final Runnable action;
        Tap(int x, int y, int w, int h, Runnable action) { this.x = x; this.y = y; this.w = w; this.h = h; this.action = action; }
    }

    static final class Page {
        final int width;                    // in Game Boy pixels
        int height;
        final List<Op> ops = new ArrayList<>();
        final List<Tap> taps = new ArrayList<>();
        boolean animated;

        Page(int width) { this.width = width; }

        void grow(int bottom) { if (bottom > height) height = bottom; }

        // a window: the game's rounded black frame on cream; w and h are best whole tiles
        void window(int x, int y, int w, int h) { windowAt(ops.size(), x, y, w, h); }

        int mark() { return ops.size(); }

        // a window drawn under what was added since mark(), for windows sized to their contents
        void windowAt(int at, int x, int y, int w, int h) {
            grow(y + h);
            ops.add(at, (c, d) -> {
                d.rect(c, x, y, w, h, cream);
                for (int i = TILE; i < w - TILE; i += TILE) {
                    int part = Math.min(TILE, w - TILE - i);
                    d.cell(c, 0xef + WINDOW_TILE, x + i, y, 0, 0, part, TILE);
                    d.cell(c, 0xee + WINDOW_TILE, x + i, y + h - TILE, 0, 0, part, TILE);
                }
                for (int j = TILE; j < h - TILE; j += TILE) {
                    int part = Math.min(TILE, h - TILE - j);
                    d.cell(c, 0xfe + WINDOW_TILE, x, y + j, 0, 0, TILE, part);
                    d.cell(c, 0xff + WINDOW_TILE, x + w - TILE, y + j, 0, 0, TILE, part);
                }
                d.cell(c, 0xfa + WINDOW_TILE, x, y);
                d.cell(c, 0xfb + WINDOW_TILE, x + w - TILE, y);
                d.cell(c, 0xfc + WINDOW_TILE, x, y + h - TILE);
                d.cell(c, 0xfd + WINDOW_TILE, x + w - TILE, y + h - TILE);
            });
        }

        // the line across a window under its title (the INFO page's), as the tile row at y
        void divider(int x, int y, int w) {
            ops.add((c, d) -> {
                d.rect(c, x + TILE, y, w - 2 * TILE, TILE, cream);
                for (int i = TILE; i < w - TILE; i += TILE)
                    d.cell(c, 0xeb + WINDOW_TILE, x + i, y, 0, 0, Math.min(TILE, w - TILE - i), TILE);
                d.cell(c, 0xec + WINDOW_TILE, x, y);
                d.cell(c, 0xed + WINDOW_TILE, x + w - TILE, y);
            });
        }

        void text(int x, int y, String s) {
            if (s == null || s.isEmpty()) return;
            grow(y + TILE);
            final String t = s;
            ops.add((c, d) -> {
                for (int i = 0; i < t.length(); i++) d.cell(c, cell(t.charAt(i)), x + i * TILE, y);
            });
        }

        // the same, faint: a choice that does nothing in the display in use
        void textFaint(int x, int y, String s) {
            if (s == null || s.isEmpty()) return;
            grow(y + TILE);
            ops.add((c, d) -> {
                int was = d.paint.getAlpha();
                d.paint.setAlpha(105);
                for (int i = 0; i < s.length(); i++) d.cell(c, cell(s.charAt(i)), x + i * TILE, y);
                d.paint.setAlpha(was);
            });
        }

        // highlighted: cream letters on a black bar, like a chosen line in the game's menus
        void textInverse(int x, int y, String s) {
            if (s == null || s.isEmpty()) return;
            grow(y + TILE + 2);
            final String t = s;
            ops.add((c, d) -> {
                d.rect(c, x - 2, y - 2, t.length() * TILE + 3, TILE + 3, black);
                d.inverse = true;
                for (int i = 0; i < t.length(); i++) d.cell(c, cell(t.charAt(i)), x + i * TILE, y);
                d.inverse = false;
            });
        }

        void textRight(int right, int y, String s) { text(right - s.length() * TILE, y, s); }

        void textCentre(int x, int w, int y, String s) { text(x + (w - s.length() * TILE) / 2, y, s); }

        // a sprite's frames (24x24, transparent), stepped with the page when `animate`
        void sprite(int x, int y, Bitmap[] frames, boolean animate) { sprite(x, y, frames, animate, 1); }

        // the same, every sprite pixel `zoom` Game Boy pixels
        void sprite(int x, int y, Bitmap[] frames, boolean animate, int zoom) {
            if (frames == null || frames.length == 0) return;
            grow(y + frames[0].getHeight() * zoom);
            if (animate && frames.length > 1) {
                animated = true;
                Moving m = (c, d) -> {
                    Bitmap b = frames[d.frame % frames.length];
                    d.bitmap(c, b, x, y, b.getWidth() * zoom, b.getHeight() * zoom, false);
                };
                ops.add(m);
                return;
            }
            ops.add((c, d) -> {
                Bitmap b = frames[0];
                d.bitmap(c, b, x, y, b.getWidth() * zoom, b.getHeight() * zoom, false);
            });
        }

        void picture(int x, int y, int w, int h, Bitmap b) {
            grow(y + h);
            ops.add((c, d) -> {
                if (b == null) d.rect(c, x, y, w, h, black);
                else d.bitmap(c, b, x, y, w, h, true);
            });
        }

        void op(int bottom, Op op) {
            grow(bottom);
            ops.add(op);
        }

        void tap(int x, int y, int w, int h, Runnable action) { taps.add(new Tap(x, y, w, h, action)); }

        // a framed button: a small window with its label in the middle
        void button(int x, int y, int w, String label, Runnable action) {
            window(x, y, w, 3 * TILE);
            textCentre(x, w, y + TILE, label);
            tap(x, y, w, 3 * TILE, action);
        }
    }

    // --- the view ---------------------------------------------------------------------------------

    static final class TileView extends View {
        private Page page;
        private final Draw draw = new Draw();
        private float downX, downY;
        private boolean down;
        private final int slop;
        private final int fixedHeight;      // 0: as tall as the page

        TileView(Context c, int fixedHeight) {
            super(c);
            this.fixedHeight = fixedHeight;
            slop = ViewConfiguration.get(c).getScaledTouchSlop();
        }

        void setPage(Page p) {
            boolean taller = page == null || p == null || p.height != page.height;
            page = p;
            if (still != null) still.forget();
            if (taller) requestLayout();
            invalidate();
        }

        Page page() { return page; }

        // the sprites' next frame
        void step(int frame) {
            draw.frame = frame;
            if (page != null && page.animated) invalidate();
        }

        @Override
        protected void onMeasure(int wSpec, int hSpec) {
            int w = MeasureSpec.getSize(wSpec);
            int h = fixedHeight > 0 ? fixedHeight : page == null ? 0 : page.height * S + 2 * S;
            if (fixedHeight < 0) h = MeasureSpec.getSize(hSpec);
            setMeasuredDimension(w, h);
        }

        private float originX() { return page == null ? 0 : Math.max(0, (getWidth() - page.width * S) / 2f); }

        @Override
        protected void onDraw(Canvas c) {
            c.drawColor(cream);
            if (page == null || !ready()) return;
            draw.ox = originX();
            draw.oy = S;
            if (Build.VERSION.SDK_INT >= 29 && page.animated && c.isHardwareAccelerated()) {
                if (still == null) still = new Still();
                still.draw(c, page, draw, getWidth(), getHeight());
                return;
            }
            for (Op op : page.ops) op.draw(c, draw);
        }

        private Still still;

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    downX = e.getX();
                    downY = e.getY();
                    down = true;
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (Math.abs(e.getX() - downX) > slop || Math.abs(e.getY() - downY) > slop) down = false;
                    return true;
                case MotionEvent.ACTION_UP:
                    if (down && page != null) {
                        float gx = (e.getX() - originX()) / S, gy = (e.getY() - S) / S;
                        for (int i = page.taps.size() - 1; i >= 0; i--) {
                            Tap t = page.taps.get(i);
                            if (gx >= t.x && gx < t.x + t.w && gy >= t.y && gy < t.y + t.h) {
                                t.action.run();
                                break;
                            }
                        }
                    }
                    down = false;
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    down = false;
                    return true;
                default:
                    return true;
            }
        }
    }

    // A page with sprites is drawn again at each of their steps, 3.7 times a second, and all that changes
    // is the sprites: a thousand tiles and more went through Java for it every time. From Android 10 the
    // ops that can't change (every Op but a Moving one) are recorded once, each run of them into a render
    // node, and a step draws those recordings and the sprites in the page's own order: the same drawing
    // calls in the same order on the same kind of canvas. The recording is made again when the page, its
    // size or place, or the tiles' colours change, or the system dropped it.
    @android.annotation.TargetApi(29)
    private static final class Still {
        private final ArrayList<Object> parts = new ArrayList<>();      // a RenderNode (a run of still ops) or a Moving op
        private final ArrayList<Integer> inks = new ArrayList<>();      // the paint's colour as each part starts
        private Page page;
        private int ops, epoch, w, h, inkAfter;
        private float ox, oy;

        void draw(Canvas c, Page p, Draw d, int w, int h) {
            boolean kept = p == page && p.ops.size() == ops && epoch == GameUi.epoch && w == this.w && h == this.h
                    && ox == d.ox && oy == d.oy;
            for (int i = 0; kept && i < parts.size(); i++)
                if (parts.get(i) instanceof RenderNode && !((RenderNode) parts.get(i)).hasDisplayList()) kept = false;
            if (!kept) {
                int ink = d.paint.getColor();
                record(p, d, w, h);
                d.paint.setColor(ink);
            }
            for (int i = 0; i < parts.size(); i++) {
                Object o = parts.get(i);
                // (the paint as the ops before left it, the first one's as the last drawing did: a bitmap
                // is drawn with the paint's alpha)
                if (i > 0) d.paint.setColor(inks.get(i));
                if (o instanceof RenderNode) c.drawRenderNode((RenderNode) o);
                else ((Op) o).draw(c, d);
            }
            d.paint.setColor(inkAfter);
        }

        void forget() {
            parts.clear();
            inks.clear();
            page = null;
        }

        private void record(Page p, Draw d, int w, int h) {
            forget();                                   // (kept only when all of it was recorded)
            RenderNode node = null;
            RecordingCanvas rc = null;
            try {
                for (Op op : p.ops) {
                    if (op instanceof Moving) {
                        if (node != null) {
                            node.endRecording();
                            node = null;
                        }
                        parts.add(op);
                        inks.add(d.paint.getColor());
                        continue;                       // (it leaves the paint's colour as it was)
                    }
                    if (node == null) {
                        node = new RenderNode("panel");
                        node.setPosition(0, 0, w, h);
                        node.setClipToBounds(false);    // the view's own clip is all there was
                        rc = node.beginRecording();
                        parts.add(node);
                        inks.add(d.paint.getColor());
                    }
                    op.draw(rc, d);
                }
            } finally {
                if (node != null) node.endRecording();
            }
            inkAfter = d.paint.getColor();
            page = p;
            ops = p.ops.size();
            epoch = GameUi.epoch;
            this.w = w;
            this.h = h;
            ox = d.ox;
            oy = d.oy;
        }
    }

    private GameUi() { }
}
