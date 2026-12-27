package org.dwmthor;

import java.io.File;
import java.lang.reflect.Field;
import java.nio.file.Files;
import java.util.List;

// Draws the lower screen's pages to PNGs from a script, a step a line (panel_shots.py writes it and the data):
//   page N ARG FILE   the text for a page and its argument      tab N         a tap on a tab
//   battle 0|1  floor N  intro N (nativeIntro)  logo (a tap on the start screen's)  set KEY VALUE (a settings row)         ra FILE       the achievements' text
//   tap X Y (in the page, Game Boy pixels)                      word TEXT     a tap on the first text that says so
//   scroll Y (Game Boy pixels, -1 the end)                      shot NAME     refresh and save the picture
public final class Shots {
    public static void main(String[] a) throws Exception {
        PanelPresentation p = new PanelPresentation(new DwmActivity(), new android.view.Display());
        p.onCreate(null);
        String said = "";
        for (String l : Files.readAllLines(new File(a[0]).toPath())) {
            String[] f = l.trim().split(" ");
            if (l.isBlank() || l.startsWith("#")) continue;
            switch (f[0]) {
                case "page": DwmActivity.pages.put(f[1] + "\t" + f[2], Files.readString(new File(f[3]).toPath())); break;
                case "battle": DwmActivity.battle = f[1].equals("1"); break;
                case "intro": DwmActivity.intro = Integer.parseInt(f[1]); break;
                case "logo": ((GameUi.TileView) get(p, "introView")).page().taps.get(0).action.run(); break;
                case "floor": DwmActivity.floor = Integer.parseInt(f[1]); break;
                case "ra": DwmActivity.ra = Files.readString(new File(f[1]).toPath()); DwmActivity.raStamp++; break;
                case "set": DwmActivity.set(Integer.parseInt(f[1]), Integer.parseInt(f[2])); break;
                case "tab": tap(((GameUi.TileView) get(p, "tabsView")).page(), 20 + Integer.parseInt(f[1]) % 4 * 72, 5 + Integer.parseInt(f[1]) / 4 * 20); break;
                case "tap": tap(page(p), Integer.parseInt(f[1]), Integer.parseInt(f[2])); break;
                case "word": word(p, l.trim().substring(5)); break;
                case "scroll": scroll(p, Integer.parseInt(f[1])); break;
                case "shot": call(p, "refresh"); call(p, "refresh"); shot(p, a[1] + "/" + f[1] + ".png"); break;
                default: throw new Exception("what is \"" + l + "\"?");
            }
            if (!DwmActivity.commands.isEmpty()) { said += l.trim() + ": commands " + DwmActivity.commands + "\n"; DwmActivity.commands.clear(); }
        }
        System.out.print(said);
    }

    private static Object get(Object o, String n) throws Exception { Field f = PanelPresentation.class.getDeclaredField(n); f.setAccessible(true); return f.get(o); }
    private static void call(Object o, String n) throws Exception { java.lang.reflect.Method m = PanelPresentation.class.getDeclaredMethod(n); m.setAccessible(true); m.invoke(o); }
    private static int tab(Object p) throws Exception { return (Integer) get(p, "tab"); }
    private static GameUi.TileView view(Object p) throws Exception { return ((GameUi.TileView[]) get(p, "views"))[tab(p)]; }
    private static GameUi.Page page(Object p) throws Exception { return view(p).page(); }

    private static void tap(GameUi.Page g, int x, int y) throws Exception {
        for (int i = g.taps.size() - 1; i >= 0; i--) {
            GameUi.Tap t = g.taps.get(i);
            if (x >= t.x && x < t.x + t.w && y >= t.y && y < t.y + t.h) { t.action.run(); return; }
        }
        throw new Exception("nothing to tap at " + x + " " + y);
    }

    private static void word(Object p, String w) throws Exception {
        for (Object[] t : DwmActivity.texts(page(p))) if (t[2].equals(w)) { tap(page(p), (Integer) t[0] + 4, (Integer) t[1] + 4); return; }
        throw new Exception("no \"" + w + "\" on the page");
    }

    private static final int H = 1080, W = 1240, TABS = (5 * 8 + 2) * GameUi.S;
    private static void scroll(Object p, int y) throws Exception {
        int most = Math.max(0, page(p).height * GameUi.S + 2 * GameUi.S - (H - TABS));
        ((android.view.View[]) get(p, "pages"))[tab(p)].scrollTo(0, y < 0 ? most : Math.min(most, y * GameUi.S));
    }

    private static void draw(java.awt.Graphics2D g, GameUi.TileView v, int y, int h, int clipTop) {
        v.width = W;
        v.height = h;
        java.awt.Graphics2D c = (java.awt.Graphics2D) g.create();
        c.clipRect(0, clipTop, W, Math.min(H, y + h) - clipTop);
        c.translate(0, y);
        v.onDraw(new android.graphics.Canvas(c));
    }

    private static void shot(Object p, String out) throws Exception {
        java.awt.image.BufferedImage im = new java.awt.image.BufferedImage(W, H, java.awt.image.BufferedImage.TYPE_INT_RGB);
        java.awt.Graphics2D g = im.createGraphics();
        g.setColor(new java.awt.Color(((android.view.View) get(p, "root")).background));
        g.fillRect(0, 0, W, H);
        android.view.View scroller = ((android.view.View[]) get(p, "pages"))[tab(p)];
        GameUi.TileView v = view(p);
        int h = tab(p) == 4 ? H - TABS : page(p).height * GameUi.S + 2 * GameUi.S;
        scroll(p, scroller.getScrollY() / GameUi.S);                // (a page that got shorter)
        draw(g, v, TABS - scroller.getScrollY(), h, TABS);
        draw(g, (GameUi.TileView) get(p, "tabsView"), 0, TABS, 0);
        GameUi.TileView intro = (GameUi.TileView) get(p, "introView");
        if (intro.visibility == 0) draw(g, intro, 0, H, 0);
        GameUi.TileView toast = (GameUi.TileView) get(p, "toastView");
        if (toast.visibility == 0 && toast.page() != null) { int th = toast.page().height * GameUi.S + 2 * GameUi.S; draw(g, toast, H - th, th, H - th); }
        toast.setVisibility(8);
        javax.imageio.ImageIO.write(im, "png", new File(out));
        System.out.println(out + ": page " + page(p).height + " high" + DwmActivity.overlaps(page(p)));
    }
}
