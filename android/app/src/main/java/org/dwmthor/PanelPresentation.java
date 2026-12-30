package org.dwmthor;

import android.app.Presentation;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffColorFilter;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Display;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;

import static org.dwmthor.GameUi.EX;
import static org.dwmthor.GameUi.LV;
import static org.dwmthor.GameUi.Page;
import static org.dwmthor.GameUi.S;
import static org.dwmthor.GameUi.TILE;
import static org.dwmthor.GameUi.TileView;
import static org.dwmthor.GameUi.pad;
import static org.dwmthor.GameUi.wrap;

// The lower screen, drawn as the game draws its menus (GameUi: its font, window frames and cursor
// from the ROM, in its cream and black). The game's pages (party, farm, library, breeding, gate map)
// come as text from the native side (src/app/panel_data.c), which reads the game's memory and its
// own ROM tables and, for breeding, runs the game's own breeding code; this class only lays them
// out. Each line of a page is tab-separated; its first field says what it is.
final class PanelPresentation extends Presentation {
    private static final int TAB_PARTY = 0, TAB_FARM = 1, TAB_LIBRARY = 2, TAB_BREED = 3, TAB_MAP = 4, TAB_STATES = 5,
            TAB_RA = 6, TAB_MENU = 7;
    private static final String[] TAB_NAMES = {"PARTY", "FARM", "LIBRARY", "BREED", "MAP", "STATES", "AWARDS", "MENU"};
    // the native page each tab shows (-1: none)
    private static final int[] TAB_PAGE = {DwmActivity.PAGE_PARTY, DwmActivity.PAGE_FARM, DwmActivity.PAGE_LIBRARY,
            DwmActivity.PAGE_BREED, DwmActivity.PAGE_MAP, -1, -1, -1};
    private static final int TABS_H = 5 * TILE;     // the tab window: two rows of four, like INFO ITEM / SKIL OPTN

    private final DwmActivity activity;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private int W;                                  // page width in Game Boy pixels (whole tiles)
    private int contentH;                           // the height under the tabs, in Game Boy pixels
    private int cols;                               // characters across a full-width window's inside
    private TileView tabsView, toastView;
    private FrameLayout root;
    private final TileView[] views = new TileView[TAB_NAMES.length];
    private final View[] pages = new View[TAB_NAMES.length];
    private int tab = 0;
    private int lastPanelStamp = -1;
    private final String[] lastPageText = new String[5];
    private final List<String[]>[] lastLines = newLines();

    @SuppressWarnings("unchecked")
    private static List<String[]>[] newLines() { return (List<String[]>[]) new List[5]; }

    // pop-ups
    private long toastUntil;

    PanelPresentation(DwmActivity activity, Display display) {
        super(activity, display);
        this.activity = activity;
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        GameUi.load();

        int px = getContext().getResources().getDisplayMetrics().widthPixels;
        int py = getContext().getResources().getDisplayMetrics().heightPixels;
        W = (px / S - 4) / TILE * TILE;
        cols = W / TILE - 2;
        contentH = py / S - TABS_H - 2;

        root = new FrameLayout(getContext());
        root.setBackgroundColor(GameUi.cream);
        LinearLayout column = new LinearLayout(getContext());
        column.setOrientation(LinearLayout.VERTICAL);
        root.addView(column);

        tabsView = new TileView(getContext(), (TABS_H + 2) * S);
        column.addView(tabsView, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        FrameLayout content = new FrameLayout(getContext());
        column.addView(content, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        for (int i = 0; i < pages.length; i++) {
            if (i == TAB_MAP) {
                views[i] = new TileView(getContext(), -1);
                pages[i] = views[i];
            } else {
                views[i] = new TileView(getContext(), 0);
                ScrollView scroll = new ScrollView(getContext());
                // a scroll bar always on show, in the windows' brown, so a longer page says so
                scroll.setVerticalScrollBarEnabled(true);
                scroll.setScrollbarFadingEnabled(false);
                scroll.setScrollBarStyle(View.SCROLLBARS_INSIDE_OVERLAY);
                scroll.setScrollBarSize(3 * S);
                if (android.os.Build.VERSION.SDK_INT >= 29) {
                    android.graphics.drawable.GradientDrawable thumb = new android.graphics.drawable.GradientDrawable();
                    thumb.setColor(0xff7b4a10);
                    thumb.setCornerRadius(2 * S);
                    android.graphics.drawable.GradientDrawable track = new android.graphics.drawable.GradientDrawable();
                    track.setColor(0x307b4a10);
                    track.setCornerRadius(2 * S);
                    scroll.setVerticalScrollbarThumbDrawable(thumb);
                    scroll.setVerticalScrollbarTrackDrawable(track);
                }
                scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
                scroll.addView(views[i]);
                pages[i] = scroll;
            }
            content.addView(pages[i]);
        }
        Page wait = new Page(W);
        message(wait, 0, "Waiting for the game…");
        for (int i = 0; i < TAB_STATES; i++) views[i].setPage(wait);

        // over the tabs and the pages until the game is on (followIntro)
        introView = new TileView(getContext(), -1);
        introH = py / S - 2;
        introView.setPage(introPage(null));
        root.addView(introView);

        toastView = new TileView(getContext(), 0);
        toastView.setVisibility(View.GONE);
        FrameLayout.LayoutParams tp = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM);
        root.addView(toastView, tp);

        setContentView(root);
        hideBars();
        select(0);
    }

    @Override
    public void onStart() {
        super.onStart();
        handler.post(tick);
        handler.post(animate);
    }

    @Override
    public void onStop() {
        handler.removeCallbacks(tick);
        handler.removeCallbacks(animate);
        super.onStop();
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            try {
                refresh();
            } catch (UnsatisfiedLinkError | RuntimeException e) {
                // the native side not up yet
            }
            handler.postDelayed(this, 200);
        }
    };

    private void select(int t) {
        if (t != tab) looksOpen = false;   // (another tab and back: the settings list again)
        tab = t;
        for (int i = 0; i < pages.length; i++) pages[i].setVisibility(t == i ? View.VISIBLE : View.GONE);
        showTabs();
        lastRaStamp = -1;
        lastPanelStamp = -1;
        slotStamp = "";
        if (t == TAB_MENU) {
            try { readSettings(); } catch (UnsatisfiedLinkError ignored) { }
            showMenu();
        }
        try {
            requestPage();
        } catch (UnsatisfiedLinkError | RuntimeException ignored) {
        }
    }

    // A gate floor brings up the MAP tab; leaving the gate puts back the tab you had before it. A tab
    // you pick on a floor stays until the next floor. From the game's memory (DwmActivity.nativeFloorKey:
    // wIsFloor $c969, the gate $c935 and floor $c939, read while no map change runs, wMapChangeState
    // $c88f; four bytes asked for five times a second, where the whole 8 KB came over as a new array).
    private int floorKey = -1;              // gate * 256 + floor, -1 off a floor
    private int tabBeforeFloor = -1;

    private void followFloor() {
        int key = DwmActivity.nativeFloorKey();
        if (key < -1) return;
        if (key == floorKey) return;
        int was = floorKey;
        floorKey = key;
        if (key >= 0) {
            if (was < 0) tabBeforeFloor = tab;
            if (tab != TAB_MAP) select(TAB_MAP);
        } else if (tabBeforeFloor >= 0) {
            if (tab != tabBeforeFloor) select(tabBeforeFloor);
            tabBeforeFloor = -1;
        }
    }

    // the tabs: a menu window of two rows of four, the cursor on the one shown
    private void showTabs() {
        Page p = new Page(W);
        p.window(0, 0, W, TABS_H);
        int colW = (W - 2 * TILE) / 4;
        for (int i = 0; i < TAB_NAMES.length; i++) {
            final int t = i;
            int x = TILE + (i % 4) * colW, y = TILE + (i / 4) * 2 * TILE;
            if (i == tab) p.text(x, y, "▶");
            p.text(x + TILE, y, TAB_NAMES[i]);
            p.tap(x, i / 4 == 0 ? 0 : TABS_H / 2, colW, TABS_H / 2, () -> select(t));
        }
        tabsView.setPage(p);
    }

    // A battle brings up the PARTY tab, with the enemies over the party; after it the tab you had before is back, unless
    // you picked another one meanwhile.
    private boolean wasBattle;
    private int tabBeforeBattle = -1;

    private void followBattle() {
        boolean battle = DwmActivity.nativeInBattle();
        if (battle == wasBattle) return;
        wasBattle = battle;
        if (battle) {
            tabBeforeBattle = tab;
            if (tab != TAB_PARTY) select(TAB_PARTY);
            pages[TAB_PARTY].scrollTo(0, 0);
        } else {
            if (tab == TAB_PARTY && tabBeforeBattle > TAB_PARTY) select(tabBeforeBattle);
            tabBeforeBattle = -1;
        }
    }

    private int pageArg(int page) {
        return page == DwmActivity.PAGE_BREED ? breedPedigree : page == DwmActivity.PAGE_LIBRARY ? libraryOpen : -1;
    }

    private void requestPage() {
        int page = TAB_PAGE[tab];
        if (page >= 0) DwmActivity.nativePanelRequest(page, pageArg(page));
    }

    // The start screen: the game's logo alone, from the player's own cartridge, on the menus' cream. A tap is any button
    // where the title asks for one. What is under it would be the start screen's own scene, not the player's game.
    private TileView introView;
    private int introH;
    private boolean introLogo;

    private Page introPage(byte[] logo) {
        Page p = new Page(W);
        p.height = introH;
        if (logo != null && logo.length > 4) {
            int w = (logo[0] & 0xff) | (logo[1] & 0xff) << 8, h = (logo[2] & 0xff) | (logo[3] & 0xff) << 8;
            int[] px = new int[w * h];
            for (int i = 0, o = 4; i < px.length; i++, o += 4)
                px[i] = (logo[o + 3] & 0xff) << 24 | (logo[o] & 0xff) << 16 | (logo[o + 1] & 0xff) << 8 | (logo[o + 2] & 0xff);
            int zoom = Math.max(1, Math.min(W / w, introH / h));
            p.sprite((W - w * zoom) / 2, (introH - h * zoom) / 2,
                    new Bitmap[] {Bitmap.createBitmap(px, w, h, Bitmap.Config.ARGB_8888)}, false, zoom);
        }
        p.tap(0, 0, W, introH, () -> {
            try { DwmActivity.nativeCommand(DwmActivity.CMD_TITLE_TAP); } catch (UnsatisfiedLinkError ignored) { }   // (not up yet)
        });
        return p;
    }

    // true while the start screen is up
    private boolean followIntro() {
        int now = DwmActivity.nativeIntro();
        if (now == 0) {
            if (introView.getVisibility() == View.VISIBLE) {
                introView.setVisibility(View.GONE);
                select(tab);                    // (its page asked for again: the player's own game now)
            }
            return false;
        }
        introView.setVisibility(View.VISIBLE);
        if (now > 0 && !introLogo && (now & DwmActivity.INTRO_LOGO) != 0) {
            byte[] logo = DwmActivity.nativeLogo();
            introLogo = logo != null;
            introView.setPage(introPage(logo));
        }
        return true;
    }

    private void refresh() {
        if (GameUi.load()) {
            silhouettes.clear();
            root.setBackgroundColor(GameUi.cream);     // (what shows under a page shorter than the screen)
            tabsView.invalidate();
            toastView.invalidate();
            introView.invalidate();
            for (TileView v : views) v.invalidate();
        }
        boolean intro = followIntro();
        // (nothing over the logo while the title waits; what is said meanwhile comes after it)
        String toasts = intro && (DwmActivity.nativeIntro() & DwmActivity.INTRO_TAP) != 0 ? null : DwmActivity.nativeTakeToasts();
        if (toasts != null && !toasts.isEmpty()) {
            String[] lines = toasts.split("\n");
            String[] f = lines[lines.length - 1].split("\t", -1);
            if (f.length >= 4) {
                boolean unlock = "0".equals(f[0]);
                showToast(unlock ? GameUi.STAR + " " + f[2] + " (" + f[1] + ")\n" + f[3] : f[2] + (f[3].isEmpty() ? "" : "\n" + f[3]));
                lastRaStamp = -1;
            }
        }
        long now = System.currentTimeMillis();
        if (toastView.getVisibility() == View.VISIBLE && now > toastUntil) toastView.setVisibility(View.GONE);
        if (intro) return;
        followFloor();
        followBattle();
        // the menu follows settings changed elsewhere too (a key on Windows, R2's fast forward)
        if (tab == TAB_MENU && readSettings()) showMenu();

        int page = TAB_PAGE[tab];
        if (page >= 0) {
            requestPage();
            int stamp = DwmActivity.nativePanelStamp();
            if (stamp != lastPanelStamp) {
                lastPanelStamp = stamp;
                String text = DwmActivity.nativePanelText();
                if (text != null) {
                    int nl = text.indexOf('\n');
                    String[] head = (nl < 0 ? text : text.substring(0, nl)).split("\t");
                    // only the page (and pedigree) this tab asked for; an older one may still be there
                    if (head.length == 2 && parse(head[0]) == page && parse(head[1]) == pageArg(page)) {
                        String body = nl < 0 ? "" : text.substring(nl + 1);
                        if (!body.equals(lastPageText[page])) {
                            lastPageText[page] = body;
                            showPage(page, body);
                        }
                    }
                }
            }
        } else if (tab == TAB_STATES) {
            showStates();
        } else if (tab == TAB_RA) {
            int stamp = DwmActivity.nativeRaStamp();
            if (stamp != lastRaStamp) {
                lastRaStamp = stamp;
                String t = DwmActivity.nativeRaText();
                if (t != null) showAchievements(t);
            }
        }
    }

    private void showPage(int page, String body) {
        List<String[]> lines = new ArrayList<>();
        for (String l : body.split("\n")) if (!l.isEmpty()) lines.add(l.split("\t", -1));
        lastLines[page] = lines;
        switch (page) {
            case DwmActivity.PAGE_PARTY: showParty(lines); break;
            case DwmActivity.PAGE_FARM: showFarm(lines); break;
            case DwmActivity.PAGE_LIBRARY: showLibrary(lines); break;
            case DwmActivity.PAGE_BREED: showBreed(lines); break;
            case DwmActivity.PAGE_MAP: showMap(lines); break;
            default: break;
        }
    }

    // a message window: wrapped text, the way the game talks to you
    private int message(Page p, int y, String text) {
        List<String> l = wrap(text, cols);
        p.window(0, y, W, 2 * TILE + l.size() * 12 - 4);
        for (int i = 0; i < l.size(); i++) p.text(TILE, y + TILE + i * 12, l.get(i));
        return y + 2 * TILE + l.size() * 12 - 4;
    }

    // a title window: a label, and something on the right
    private int titleBar(Page p, int y, String left, String right) {
        p.window(0, y, W, 3 * TILE);
        p.text(TILE, y + TILE, left);
        if (right != null) p.textRight(W - TILE, y + TILE, right);
        return y + 3 * TILE;
    }

    private void showToast(String text) {
        Page p = new Page(W);
        message(p, 0, text);
        toastView.setPage(p);
        toastView.setVisibility(View.VISIBLE);
        toastUntil = System.currentTimeMillis() + 5000;
    }

    // --- a monster, from an "M" line ------------------------------------------------------------
    // M where rec species name speciesName level plus gender hp maxHp mp maxMp atk def agl int toNext
    //   grown wild personality status family egg dad mom skills("name:mp;...")

    private static final String[] FAMILIES = {"Slime", "Dragon", "Beast", "Bird", "Plant", "Bug", "Devil", "Zombie", "Material", "Boss"};

    private static int familyIndex(String name) {
        for (int i = 0; i < FAMILIES.length; i++) if (FAMILIES[i].equalsIgnoreCase(name)) return i;
        return -1;
    }

    private static final class Mon {
        String where, name, speciesName, gender, personality, family, dad, mom, skills;
        int rec, species, level, plus, hp, maxHp, mp, maxMp, atk, def, agl, intel, toNext, grown, wild, status, egg;

        static Mon of(String[] f) {
            if (f.length < 27 || !f[0].equals("M")) return null;
            Mon m = new Mon();
            m.where = f[1]; m.rec = parse(f[2]); m.species = parse(f[3]); m.name = f[4]; m.speciesName = f[5];
            m.level = parse(f[6]); m.plus = parse(f[7]); m.gender = f[8]; m.hp = parse(f[9]); m.maxHp = parse(f[10]);
            m.mp = parse(f[11]); m.maxMp = parse(f[12]); m.atk = parse(f[13]); m.def = parse(f[14]); m.agl = parse(f[15]);
            m.intel = parse(f[16]); m.toNext = parse(f[17]); m.grown = parse(f[18]); m.wild = parse(f[19]);
            m.personality = f[20]; m.status = parse(f[21]); m.family = f[22]; m.egg = parse(f[23]); m.dad = f[24];
            m.mom = f[25]; m.skills = f[26];
            return m;
        }

        String sign() { return gender.equals("F") ? GameUi.FEMALE : GameUi.MALE; }

        String shown() { return name.isEmpty() ? speciesName : name; }
    }

    private static String statusText(int s) {
        if ((s & 0x80) != 0) return "FAINTED";
        if ((s & 0x01) != 0) return "CURSED";
        if ((s & 0x04) != 0) return "POISONED";
        if ((s & 0x02) != 0) return "ASLEEP";
        if ((s & 0x08) != 0) return "PARALYSED";
        if ((s & 0x10) != 0) return "CONFUSED";
        return "";
    }

    private static String skillsText(String skills) {
        if (skills.isEmpty()) return "No skills yet";
        StringBuilder b = new StringBuilder();
        for (String s : skills.split(";")) {
            int c = s.lastIndexOf(':');
            if (b.length() > 0) b.append("  ");
            if (c < 0) { b.append(s); continue; }
            int mp = parse(s.substring(c + 1));
            b.append(s, 0, c).append(mp >= 999 ? "(ALL)" : mp > 0 ? "(" + mp + ")" : "");
        }
        return b.toString();
    }

    // A monster's window, laid out like the game's INFO page: the name, gender and level over a
    // line, then the sprite beside its numbers. `live` steps the sprite as the menu does.
    private int monsterCard(Page p, int y, Mon m, boolean live) {
        int mark = p.mark();
        int r = y + TILE;
        if (m.egg != 0) {
            p.text(TILE, r, "EGG");
            p.textRight(W - TILE, r, m.egg == 2 ? m.speciesName : "NOT APPRAISED");
            r += 2 * TILE;
            p.divider(0, r - TILE, W);
            p.sprite(TILE, r + 2, avatar(-1), false);
            if (!m.dad.isEmpty()) {
                for (String l : wrap("From " + m.dad + " & " + m.mom, cols - 4)) {
                    p.text(5 * TILE, r + 4, l);
                    r += 12;
                }
            }
            r = Math.max(r, y + 6 * TILE);
            p.windowAt(mark, 0, y, W, r - y);
            return r + 4;
        }
        p.text(TILE, r, m.shown() + " " + m.sign() + " " + LV + ":" + m.level + (m.plus > 0 ? " +" + m.plus : ""));
        p.textRight(W - TILE, r, m.personality);
        p.divider(0, r + TILE, W);
        int b = r + 2 * TILE + 4;
        p.sprite(6, b - 8, avatar(m.species), live && (m.status & 0x80) == 0, 2);
        int c1 = 7 * TILE, c2 = 19 * TILE, c3 = 28 * TILE;
        p.text(c1, b, "HP:" + pad(m.hp, 3) + "/" + pad(m.maxHp, 3));
        p.text(c1, b + 12, "MP:" + pad(m.mp, 3) + "/" + pad(m.maxMp, 3));
        int fam = familyIndex(m.family);
        p.text(c1, b + 24, (fam >= 0 ? GameUi.emblem(fam) : "") + m.family);
        p.text(c2, b, "ATK:" + pad(m.atk, 3));
        p.text(c2, b + 12, "DEF:" + pad(m.def, 3));
        p.text(c2, b + 24, "WLD:" + pad(m.wild, 3));
        p.text(c3, b, "AGL:" + pad(m.agl, 4));
        p.text(c3, b + 12, "INT:" + pad(m.intel, 4));
        p.text(c3, b + 24, statusText(m.status));
        r = b + 40;
        p.text(TILE, r, m.toNext > 0 ? "NEXT LV " + EX + ":" + m.toNext : "NO MORE " + EX);
        p.textRight(W - TILE, r, m.level >= m.grown ? "FULLY GROWN" : "GROWS TO " + LV + ":" + m.grown);
        r += 12;
        if (!m.dad.isEmpty()) {
            p.text(TILE, r, "DAD: " + m.dad);
            p.text(TILE, r + 12, "MOM: " + m.mom);
            r += 24;
        }
        p.divider(0, r, W);
        r += TILE + 4;
        for (String l : wrap(skillsText(m.skills), cols)) {
            p.text(TILE, r, l);
            r += 12;
        }
        r += 4;
        p.windowAt(mark, 0, y, W, r - y);
        return r + 4;
    }

    // "P loaded player gold hours minutes owned": the player, gold and play time, like the game's G window
    private int header(Page p, List<String[]> lines) {
        for (String[] f : lines)
            if (f[0].equals("P") && f.length >= 7) {
                if (!f[1].equals("1")) return message(p, 0, "Waiting for a game to be loaded…") + 4;
                p.window(0, 0, 12 * TILE, 3 * TILE);
                p.text(TILE, TILE, f[2]);
                p.window(12 * TILE, 0, 13 * TILE, 3 * TILE);
                p.text(13 * TILE, TILE, "G");
                p.textRight(24 * TILE, TILE, f[3]);
                p.window(25 * TILE, 0, W - 25 * TILE, 3 * TILE);
                p.text(26 * TILE, TILE, "TIME");
                p.textRight(W - TILE, TILE, f[4] + ":" + String.format("%02d", parse(f[5])));
                return 3 * TILE + 4;
            }
        return 0;
    }

    // --- Party -----------------------------------------------------------------------------------

    private void showParty(List<String[]> lines) {
        Page p = new Page(W);
        int y = header(p, lines);
        y = enemies(p, y, lines);
        int n = 0;
        for (String[] f : lines) {
            Mon m = Mon.of(f);
            if (m == null) continue;
            y = monsterCard(p, y, m, true);
            n++;
        }
        if (n == 0) message(p, y, "No monsters in the party yet.");
        views[TAB_PARTY].setPage(p);
    }

    // the battle's enemies side by side, "E species name family new standing": NEW is one the Library doesn't have yet
    private int enemies(Page p, int y, List<String[]> lines) {
        List<String[]> list = new ArrayList<>();
        for (String[] f : lines) if (f[0].equals("E") && f.length >= 6) list.add(f);
        if (list.isEmpty()) return y;
        p.window(0, y, W, 8 * TILE + 4);
        p.text(TILE, y + TILE, "ENEMIES");
        p.divider(0, y + 2 * TILE, W);
        int cell = (W - 2 * TILE) / 3, r = y + 3 * TILE + 2;
        for (int i = 0; i < list.size() && i < 3; i++) {
            String[] f = list.get(i);
            int x = TILE + i * cell, fam = familyIndex(f[3]);
            boolean up = f[5].equals("1");
            p.sprite(x - 3, r + 2, avatar(parse(f[1])), up);    // (a name of nine letters ends where the next picture starts)
            p.text(x + 3 * TILE, r, f[2]);
            p.text(x + 3 * TILE, r + 11, (fam >= 0 ? GameUi.emblem(fam) : "") + f[3]);
            if (!up) p.text(x + 3 * TILE, r + 22, "FAINTED");
            else if (f[4].equals("1")) p.textInverse(x + 3 * TILE + 2, r + 22, "NEW");
        }
        return y + 8 * TILE + 8;
    }

    // --- Farm: the farm, the eggs, and the monsters asleep in the save -----------------------------

    private void showFarm(List<String[]> lines) {
        List<Mon> farm = new ArrayList<>(), eggs = new ArrayList<>(), sleep = new ArrayList<>();
        for (String[] f : lines) {
            Mon m = Mon.of(f);
            if (m == null) continue;
            if (m.where.equals("farm")) farm.add(m);
            else if (m.where.equals("egg")) eggs.add(m);
            else sleep.add(m);
        }
        Page p = new Page(W);
        int y = header(p, lines);
        y = titleBar(p, y, "AT THE FARM", Integer.toString(farm.size())) + 4;
        for (Mon m : farm) y = monsterCard(p, y, m, false);
        if (farm.isEmpty()) y = message(p, y, "Nobody at the farm.") + 4;
        y = titleBar(p, y, "EGGS", Integer.toString(eggs.size())) + 4;
        for (Mon m : eggs) y = monsterCard(p, y, m, false);
        if (eggs.isEmpty()) y = message(p, y, "No eggs.") + 4;
        if (!sleep.isEmpty()) {
            y = titleBar(p, y, "ASLEEP", Integer.toString(sleep.size())) + 4;
            for (Mon m : sleep) y = monsterCard(p, y, m, false);
        }
        views[TAB_FARM].setPage(p);
    }

    // --- Library: every species by family, the ones you've obtained in colour -----------------------

    private int libraryOpen = -1;                   // the species whose card is open, -1 for none
    private static final int LIB_ROW = 40;

    // An open card, under its row: the picture, the skills it learns by itself, and which of your monsters make it.
    // "C id skills", then "K pedigree partner ready" for each pair, "N more" for those left out
    private int libraryCard(Page p, int y, String[] mon, List<String[]> lines) {
        p.divider(0, y, W);
        int r = y + TILE + 4, x = 7 * TILE;
        p.sprite(6, r - 4, avatar(parse(mon[1])), true, 2);
        String skills = null;
        for (String[] f : lines) if (f[0].equals("C") && f.length >= 3 && f[1].equals(mon[1])) skills = f[2];
        p.text(x, r, mon[2]);
        p.textRight(W - TILE, r, "CLOSE");
        r += 14;
        if (skills == null) {
            p.text(x, r, "…");
            return y + 7 * TILE;
        }
        for (String l : wrap("LEARNS: " + skills, cols - 6)) {
            p.text(x, r, l);
            r += 12;
        }
        r = Math.max(r + 2, y + 7 * TILE);
        boolean any = false;
        for (String[] f : lines) {
            if (f[0].equals("K") && f.length >= 4) {
                if (!any) {
                    p.text(TILE, r, "YOU CAN MAKE IT, PEDIGREE FIRST:");
                    r += 12;
                }
                any = true;
                p.text(2 * TILE, r, f[1] + " + " + f[2] + (f[3].equals("1") ? "" : " (both need " + LV + ":10)"));
                r += 12;
            } else if (f[0].equals("N") && f.length >= 2) {
                p.text(2 * TILE, r, "and " + f[1] + " more");
                r += 12;
            }
        }
        if (!any) {
            p.text(TILE, r, "Not from your monsters yet.");
            r += 12;
        }
        p.divider(0, r, W);
        return r + TILE + 4;
    }

    private void openLibrary(int species) {
        libraryOpen = libraryOpen == species ? -1 : species;
        lastPanelStamp = -1;
        requestPage();
        if (lastLines[DwmActivity.PAGE_LIBRARY] != null) showLibrary(lastLines[DwmActivity.PAGE_LIBRARY]);
    }

    // "L id name family obtained"
    private void showLibrary(List<String[]> lines) {
        List<String> groupNames = new ArrayList<>();
        List<List<String[]>> groups = new ArrayList<>();
        int got = 0, total = 0;
        for (String[] f : lines) {
            if (!f[0].equals("L") || f.length < 5) continue;
            int g = groupNames.indexOf(f[3]);
            if (g < 0) {
                g = groupNames.size();
                groupNames.add(f[3]);
                groups.add(new ArrayList<>());
            }
            groups.get(g).add(f);
            total++;
            if (f[4].equals("1")) got++;
        }
        Page p = new Page(W);
        int y = titleBar(p, 0, "LIBRARY", got + "/" + total) + 4;
        int cell = (W - 2 * TILE) / 3;
        for (int g = 0; g < groups.size(); g++) {
            List<String[]> list = groups.get(g);
            int have = 0;
            for (String[] f : list) if (f[4].equals("1")) have++;
            int mark = p.mark();
            int fam = familyIndex(groupNames.get(g));
            p.text(TILE, y + TILE, (fam >= 0 ? GameUi.emblem(fam) : "") + groupNames.get(g) + " family");
            p.textRight(W - TILE, y + TILE, have + "/" + list.size());
            p.divider(0, y + 2 * TILE, W);
            int r = y + 3 * TILE + 4;
            for (int i = 0; i < list.size(); i += 3) {
                String[] open = null;
                for (int k = i; k < i + 3 && k < list.size(); k++) {
                    String[] f = list.get(k);
                    boolean own = f[4].equals("1");
                    int cx = TILE + (k - i) * cell;
                    final int sp = parse(f[1]);
                    p.sprite(cx + (cell - 24) / 2, r, own ? avatar(sp) : silhouette(sp), false);
                    String name = own ? f[2] : "?????";
                    if (own && sp == libraryOpen) {
                        open = f;
                        p.textInverse(cx + (cell - name.length() * TILE) / 2, r + 26, name);
                    } else {
                        p.textCentre(cx, cell, r + 26, name);
                    }
                    if (own) p.tap(cx, r - 2, cell, LIB_ROW, () -> openLibrary(sp));
                }
                r += LIB_ROW;
                if (open != null) {
                    int top = r;
                    r = libraryCard(p, r, open, lines);
                    p.tap(0, top, W, r - top, () -> openLibrary(libraryOpen));
                }
            }
            int bottom = r + 4;
            p.windowAt(mark, 0, y, W, bottom - y);
            y = bottom + 4;
        }
        views[TAB_LIBRARY].setPage(p);
    }

    // --- Breed: choose the pedigree, see every partner's child ----------------------------------------
    // The children come from the game's own breeding code (run and undone between frames), so they
    // are exactly what the shrine would give. Gender and resistances are rolled at random then.

    private int breedPedigree = -1;
    private static final int CHIP_H = 72;           // a monster in the pedigree list: sprite, name, level

    // "M ..." for each owned monster, then "B partnerRec name speciesName level gender why ok
    // childSpecies childName plus egg grown hp mp atk def agl int skills"
    private void showBreed(List<String[]> lines) {
        Page p = new Page(W);
        int y = message(p, 0, "Pick the pedigree, the first monster you choose at the shrine. Each partner's child comes from the game's own breeding code.") + 4;
        List<Mon> mons = new ArrayList<>();
        for (String[] f : lines) {
            Mon m = Mon.of(f);
            if (m != null) mons.add(m);
        }
        int mark = p.mark();
        p.text(TILE, y + TILE, "PEDIGREE");
        p.divider(0, y + 2 * TILE, W);
        int cell = (W - 2 * TILE) / 4, r = y + 3 * TILE + 4;
        for (int i = 0; i < mons.size(); i++) {
            Mon m = mons.get(i);
            final int rec = m.rec;
            int cx = TILE + (i % 4) * cell, cy = r + (i / 4) * CHIP_H;
            p.sprite(cx + (cell - 48) / 2, cy - 6, avatar(m.species), false, 2);
            String name = m.shown();
            if (name.length() > cell / TILE - 2) name = name.substring(0, cell / TILE - 2);
            p.textCentre(cx, cell, cy + 44, (rec == breedPedigree ? "▶" : "") + name + m.sign());
            p.textCentre(cx, cell, cy + 56, LV + ":" + m.level + (m.plus > 0 ? " +" + m.plus : ""));
            p.tap(cx, cy - 4, cell, CHIP_H, () -> {
                breedPedigree = rec;
                lastPanelStamp = -1;
                DwmActivity.nativePanelRequest(DwmActivity.PAGE_BREED, rec);
                if (lastLines[DwmActivity.PAGE_BREED] != null) showBreed(lastLines[DwmActivity.PAGE_BREED]);
            });
        }
        int bottom = r + Math.max(1, (mons.size() + 3) / 4) * CHIP_H;
        if (mons.isEmpty()) p.text(TILE, r, "No monsters yet.");
        p.windowAt(mark, 0, y, W, bottom - y);
        y = bottom + 4;
        if (breedPedigree < 0) {
            views[TAB_BREED].setPage(p);
            return;
        }
        int n = 0;
        for (String[] f : lines) {
            if (!f[0].equals("B") || f.length < 20) continue;
            n++;
            boolean can = f[6].isEmpty(), ok = f[7].equals("1");
            mark = p.mark();
            r = y + TILE;
            p.sprite(6, r - 4, avatar(speciesOf(lines, parse(f[1]))), false, 2);
            // (the arrow starts at column 19)
            String level = (f[5].equals("F") ? GameUi.FEMALE : GameUi.MALE) + " " + LV + ":" + f[4], who = f[2].isEmpty() ? f[3] : f[2];
            p.text(7 * TILE, r + 6, who.substring(0, Math.min(who.length(), 11 - level.length())) + level);
            p.text(7 * TILE, r + 18, f[3]);
            p.text(19 * TILE, r + 12, "→");
            if (ok) {
                p.sprite(20 * TILE + 2, r - 4, avatar(parse(f[8])), false, 2);
                p.text(26 * TILE, r + 6, f[9]);
                p.text(26 * TILE, r + 18, "+" + f[10]);
            } else {
                p.text(26 * TILE, r + 12, "?");
            }
            r += 5 * TILE + 4;
            if (!can) {
                p.divider(0, r, W);
                r += TILE + 4;
                for (String l : wrap("CAN'T BREED: " + f[6], cols)) {
                    p.text(TILE, r, l);
                    r += 12;
                }
            } else if (ok && f[11].equals("1")) {
                p.divider(0, r, W);
                r += TILE + 4;
                p.text(TILE, r, "GROWS TO " + LV + ":" + f[12]);
                r += 12;
                p.text(TILE, r, "HP:" + pad(parse(f[13]), 4) + "  MP:" + pad(parse(f[14]), 4) + "  ATK:" + pad(parse(f[15]), 4));
                r += 12;
                p.text(TILE, r, "DEF:" + pad(parse(f[16]), 3) + "  AGL:" + pad(parse(f[17]), 3) + "  INT:" + pad(parse(f[18]), 4));
                r += 12;
                for (String l : wrap("CAN LEARN: " + (f[19].isEmpty() ? "nothing" : f[19].replace(";", ", ")), cols)) {
                    p.text(TILE, r, l);
                    r += 12;
                }
            }
            r += 4;
            p.windowAt(mark, 0, y, W, r - y);
            y = r + 4;
        }
        if (n == 0) message(p, y, "No other monsters to breed with.");
        else message(p, y, "The child's gender and resistances are rolled at the shrine.");
        views[TAB_BREED].setPage(p);
    }

    private static int speciesOf(List<String[]> lines, int rec) {
        for (String[] f : lines) {
            Mon m = Mon.of(f);
            if (m != null && m.rec == rec) return m.species;
        }
        return -1;
    }

    // --- Map: the gate floor you're on ------------------------------------------------------------

    // Lines: "F on gate floor count style", "S screen room visited blocks", "X bx by" (exit),
    // "T bx by box opened contents", "O bx by" (visitor), "Y bx by facing". A floor is 4x4 screens
    // of 10x8 blocks. Screens you've walked through are drawn wall by wall; screens the game marks
    // seen that this panel hasn't watched (a MapHerb, say) are drawn from their room shape.
    // exits of each room type (8 up, 4 down, 2 left, 1 right)
    private static final int[] EXITS = {0xf, 0x7, 0xb, 0xd, 0xe, 0x3, 0x5, 0x6, 0x9, 0xa, 0xc, 0x8, 0x4, 0x2, 0x1, 0x0};
    // the game's arrows for the way you face (0 down, 1 left, 2 up, 3 right)
    private static final String[] FACING = {"↓", "←", "↑", "→"};

    private void showMap(List<String[]> lines) {
        Page p = new Page(W);
        String[] head = null;
        for (String[] f : lines) if (f[0].equals("F")) head = f;
        if (head == null || head.length < 6 || !head[1].equals("1")) {
            message(p, 0, "Not in a gate. Inside a gate this shows the floor you're on: the screens you've walked through, the exit once you've found it, chests and items, the floor's visitor, and you.");
            views[TAB_MAP].setPage(p);
            return;
        }
        int y = titleBar(p, 0, "GATE " + (parse(head[2]) + 1), "FLOOR " + head[3]) + 4;
        int legendH = 3 * TILE;
        int availH = contentH - y - legendH - 4 - 2 * TILE, availW = W - 2 * TILE;
        final float cell = Math.min(availW / 40f, availH / 32f);
        final float mw = cell * 40, mh = cell * 32;
        int frameW = W, frameH = (int) Math.ceil(mh) + 2 * TILE;
        p.window(0, y, frameW, frameH);
        final float ox = (W - mw) / 2f, oy = y + TILE;
        final List<String[]> l = lines;
        p.op(y + frameH, (c, d) -> {
            for (String[] f : l) {
                if (!f[0].equals("S") || f.length < 5 || !f[3].equals("1")) continue;
                int s = parse(f[1]), room = parse(f[2]);
                float sx = ox + (s % 4) * 10 * cell, sy = oy + (s / 4) * 8 * cell;
                if (f[4].length() == 80) {
                    for (int i = 0; i < 80; i++)
                        if (f[4].charAt(i) != '.') d.rect(c, sx + (i % 10) * cell, sy + (i / 10) * cell, cell, cell, GameUi.black);
                } else if ((room >> 4) != 0xf) {
                    // the room's shape: walls round a floor, open where it has exits
                    int ex = EXITS[(room >> 4) & 0xf];
                    d.rect(c, sx, sy, 10 * cell, cell, GameUi.black);
                    d.rect(c, sx, sy + 7 * cell, 10 * cell, cell, GameUi.black);
                    d.rect(c, sx, sy, cell, 8 * cell, GameUi.black);
                    d.rect(c, sx + 9 * cell, sy, cell, 8 * cell, GameUi.black);
                    if ((ex & 8) != 0) d.rect(c, sx + 4 * cell, sy, 2 * cell, cell, GameUi.cream);
                    if ((ex & 4) != 0) d.rect(c, sx + 4 * cell, sy + 7 * cell, 2 * cell, cell, GameUi.cream);
                    if ((ex & 2) != 0) d.rect(c, sx, sy + 3 * cell, cell, 2 * cell, GameUi.cream);
                    if ((ex & 1) != 0) d.rect(c, sx + 9 * cell, sy + 3 * cell, cell, 2 * cell, GameUi.cream);
                } else {
                    continue;
                }
            }
            // where one screen meets the next: a dotted orange line
            for (int i = 1; i < 4; i++)
                for (float t = 0; t < mh; t += 2) d.rect(c, ox + i * 10 * cell - 0.25f, oy + t, 0.5f, 1, GameUi.orange);
            for (int i = 1; i < 4; i++)
                for (float t = 0; t < mw; t += 2) d.rect(c, ox + t, oy + i * 8 * cell - 0.25f, 1, 0.5f, GameUi.orange);
        });
        // the marks, in the game's own glyphs, centred on their block
        for (String[] f : lines) {
            String mark = null;
            int bx = 0, by = 0;
            if (f[0].equals("X") && f.length >= 3) { mark = GameUi.STAR; bx = parse(f[1]); by = parse(f[2]); }
            else if (f[0].equals("T") && f.length >= 5) {
                if (f[4].equals("1")) continue;
                mark = f[3].equals("1") ? "*" : "!";
                bx = parse(f[1]); by = parse(f[2]);
            } else if (f[0].equals("O") && f.length >= 3) { mark = "?"; bx = parse(f[1]); by = parse(f[2]); }
            else if (f[0].equals("Y") && f.length >= 4) { mark = FACING[parse(f[3]) & 3]; bx = parse(f[1]); by = parse(f[2]); }
            if (mark == null) continue;
            p.text(Math.round(ox + (bx + 0.5f) * cell - 4), Math.round(oy + (by + 0.5f) * cell - 4), mark);
        }
        y += frameH;
        p.window(0, y, W, legendH);
        p.text(TILE, y + TILE, "↑YOU " + GameUi.STAR + "EXIT *CHEST !ITEM ?VISITOR");
        views[TAB_MAP].setPage(p);
    }

    // --- avatars: the monster's sprite frames 0 and 1 (facing you), from the ROM (src/app/avatar.c)

    private static final int AVATAR = 24;           // the native side's frame size
    private final HashMap<Integer, Bitmap[]> avatarCache = new HashMap<>();
    private final HashMap<Integer, Bitmap[]> silhouettes = new HashMap<>();
    private int avatarFrame;

    private Bitmap[] avatar(int species) {
        if (avatarCache.containsKey(species)) return avatarCache.get(species);
        Bitmap[] frames = null;
        byte[] rgba = null;
        try {
            if (species >= 0) rgba = DwmActivity.nativeAvatar(species);
        } catch (UnsatisfiedLinkError ignored) {
        }
        if (rgba != null && rgba.length >= 2 * AVATAR * AVATAR * 4) {
            frames = new Bitmap[2];
            for (int f = 0; f < 2; f++) {
                int[] px = new int[AVATAR * AVATAR];
                for (int p = 0; p < px.length; p++) {
                    int o = (f * AVATAR * AVATAR + p) * 4;
                    px[p] = (rgba[o + 3] & 0xff) << 24 | (rgba[o] & 0xff) << 16 | (rgba[o + 1] & 0xff) << 8 | (rgba[o + 2] & 0xff);
                }
                frames[f] = Bitmap.createBitmap(px, AVATAR, AVATAR, Bitmap.Config.ARGB_8888);
            }
        }
        avatarCache.put(species, frames);
        return frames;
    }

    // a species not obtained yet: its outline, in the menu's black
    private Bitmap[] silhouette(int species) {
        if (silhouettes.containsKey(species)) return silhouettes.get(species);
        Bitmap[] a = avatar(species), out = null;
        if (a != null) {
            Bitmap b = Bitmap.createBitmap(AVATAR, AVATAR, Bitmap.Config.ARGB_8888);
            Paint paint = new Paint();
            paint.setColorFilter(new PorterDuffColorFilter(GameUi.black, PorterDuff.Mode.SRC_IN));
            new Canvas(b).drawBitmap(a[0], 0, 0, paint);
            out = new Bitmap[] {b};
        }
        silhouettes.put(species, out);
        return out;
    }

    // the menu's step: the frame changes every 16 frames of the game (bit 4 of wFrameCounter)
    private final Runnable animate = new Runnable() {
        @Override
        public void run() {
            avatarFrame ^= 1;
            views[tab].step(avatarFrame);
            handler.postDelayed(this, 268);
        }
    };

    // --- States: where you left off, and four slots, each with the picture it was saved at --------

    private static final int THUMB_W = 160, THUMB_H = 144;
    private final long[] slotArmedUntil = new long[DwmActivity.STATE_SLOTS + 1], loadArmedUntil = new long[DwmActivity.STATE_SLOTS + 1];
    private final Bitmap[] slotThumb = new Bitmap[DwmActivity.STATE_SLOTS + 1];
    private final String[] slotWhen = new String[DwmActivity.STATE_SLOTS + 1];
    private String slotStamp = "";

    // saving over a slot that holds a state asks for a second tap
    private void saveSlot(int n) {
        java.io.File f = new java.io.File(activity.getFilesDir(), "state" + n + ".state");
        long now = System.currentTimeMillis();
        if (f.exists() && now > slotArmedUntil[n]) {
            slotArmedUntil[n] = now + 3000;
            slotStamp = "";
            showStates();
            return;
        }
        slotArmedUntil[n] = 0;
        DwmActivity.nativeCommand(DwmActivity.CMD_SLOT_SAVE + n);
    }

    // a load throws away what was played since the last save: it asks for a second tap too
    private void loadSlot(int n) {
        long now = System.currentTimeMillis();
        boolean there = new java.io.File(activity.getFilesDir(), (n == 0 ? "resume" : "state" + n) + ".state").exists();
        if (there && now > loadArmedUntil[n]) {
            loadArmedUntil[n] = now + 3000;
            slotStamp = "";
            showStates();
            return;
        }
        loadArmedUntil[n] = 0;
        DwmActivity.nativeCommand(DwmActivity.CMD_SLOT_LOAD + n);
    }

    private void showStates() {
        long now = System.currentTimeMillis();
        StringBuilder stamp = new StringBuilder();
        java.io.File dir = activity.getFilesDir();
        for (int n = 0; n <= DwmActivity.STATE_SLOTS; n++) {
            if (slotArmedUntil[n] != 0 && now > slotArmedUntil[n]) slotArmedUntil[n] = 0;
            if (loadArmedUntil[n] != 0 && now > loadArmedUntil[n]) loadArmedUntil[n] = 0;
            String base = n == 0 ? "resume" : "state" + n;
            stamp.append(new java.io.File(dir, base + ".state").lastModified()).append(',')
                 .append(new java.io.File(dir, base + ".thumb").lastModified()).append(',')
                 .append(slotArmedUntil[n] != 0).append(loadArmedUntil[n] != 0).append(';');
        }
        // the files change only when a slot is saved: read them again only then
        if (stamp.toString().equals(slotStamp)) return;
        slotStamp = stamp.toString();
        java.text.SimpleDateFormat fmt = new java.text.SimpleDateFormat("MMM d  HH:mm", java.util.Locale.US);
        for (int n = 0; n <= DwmActivity.STATE_SLOTS; n++) {
            String base = n == 0 ? "resume" : "state" + n;
            java.io.File state = new java.io.File(dir, base + ".state");
            slotWhen[n] = state.exists() ? fmt.format(new java.util.Date(state.lastModified())) : "Empty";
            slotThumb[n] = thumb(new java.io.File(dir, base + ".thumb"));
        }
        Page p = new Page(W);
        int y = 0;
        int tw = THUMB_W / 2, th = THUMB_H / 2;
        for (int n = 0; n <= DwmActivity.STATE_SLOTS; n++) {
            final int slot = n;
            int h = th + 2 * TILE;
            p.window(0, y, W, h);
            p.picture(TILE, y + TILE, tw, th, slotThumb[n]);
            int x = TILE + tw + TILE;
            p.text(x, y + TILE, n == 0 ? "WHERE YOU LEFT OFF" : "SLOT " + n);
            p.text(x, y + TILE + 14, slotWhen[n]);
            p.button(x, y + h - 4 * TILE, 9 * TILE, loadArmedUntil[n] != 0 ? "AGAIN?" : "LOAD", () -> loadSlot(slot));
            if (n > 0)
                p.button(x + 10 * TILE, y + h - 4 * TILE, 12 * TILE, slotArmedUntil[n] != 0 ? "AGAIN?" : "SAVE", () -> saveSlot(slot));
            y += h + 4;
        }
        message(p, y, "A slot keeps the game exactly as it is now, apart from your in-game save.");
        views[TAB_STATES].setPage(p);
    }

    private Bitmap thumb(java.io.File f) {
        if (!f.exists() || f.length() != THUMB_W * THUMB_H * 4) return null;
        byte[] b = new byte[THUMB_W * THUMB_H * 4];
        try (java.io.FileInputStream in = new java.io.FileInputStream(f)) {
            int got = 0;
            while (got < b.length) {
                int r = in.read(b, got, b.length - got);
                if (r < 0) return null;
                got += r;
            }
        } catch (java.io.IOException e) {
            return null;
        }
        int[] px = new int[THUMB_W * THUMB_H];
        for (int p = 0; p < px.length; p++)
            px[p] = 0xff000000 | (b[p * 4] & 0xff) << 16 | (b[p * 4 + 1] & 0xff) << 8 | (b[p * 4 + 2] & 0xff);
        return Bitmap.createBitmap(px, THUMB_W, THUMB_H, Bitmap.Config.ARGB_8888);
    }

    // --- Achievements ----------------------------------------------------------------------------

    private int lastRaStamp = -1;
    private int loginState = 0;

    private void showAchievements(String text) {
        String title = "", line = "", user = "", msg = "";
        List<String[]> list = new ArrayList<>();
        for (String l : text.split("\n")) {
            String[] f = l.split("\t", -1);
            if (f.length == 0) continue;
            if (f[0].equals("L") && f.length >= 4) {
                loginState = parse(f[1]);
                user = f[2];
                msg = f[3];
            } else if (f[0].equals("G") && f.length >= 3) {
                title = f[1];
                line = f[2];
            } else if (f[0].equals("A") && f.length >= 8) {
                list.add(f);
            }
        }
        String state;
        switch (loginState) {
            case 1: state = "Signing in…"; break;
            case 2: state = "Signed in as " + user + (msg.isEmpty() ? "" : ". " + msg); break;
            case 3: state = "Sign-in failed: " + msg; break;
            default: state = "Not signed in. Sign in with a free RetroAchievements account to earn achievements. They are casual (softcore) only.";
        }
        if (!line.isEmpty()) state += "\n" + line;
        Page p = new Page(W);
        int mark = p.mark();
        p.text(TILE, TILE, title.isEmpty() ? "RETROACHIEVEMENTS" : title);
        p.divider(0, 2 * TILE, W);
        int r = 3 * TILE + 4;
        for (String l : wrap(state, cols)) {
            p.text(TILE, r, l);
            r += 12;
        }
        if (loginState != 1) {
            p.button(TILE, r + 2, 14 * TILE, loginState == 2 ? "SIGN OUT" : "SIGN IN", () -> {
                if (loginState == 2) DwmActivity.nativeCommand(DwmActivity.CMD_RA_LOGOUT);
                else activity.openLogin();
            });
            r += 3 * TILE + 4;
        }
        r += 4;
        p.windowAt(mark, 0, 0, W, r);
        int y = r + 4;
        for (String[] f : list) {
            int bucket = parse(f[2]);
            mark = p.mark();
            String head = (bucket == 0 ? GameUi.STAR : bucket == 1 ? "▷" : "·") + " " + f[4];
            List<String> t = wrap(head, cols - 6);
            r = y + TILE;
            p.textRight(W - TILE, r, "(" + f[3] + ")");
            for (String l : t) {
                p.text(TILE, r, l);
                r += 12;
            }
            for (String l : wrap(f[5] + (f[6].isEmpty() ? "" : "  " + f[6]), cols)) {
                p.text(TILE, r, l);
                r += 12;
            }
            r += 4;
            p.windowAt(mark, 0, y, W, r - y);
            y = r + 4;
        }
        if (list.isEmpty() && loginState == 2) message(p, y, "No achievement set loaded for this game.");
        views[TAB_RA].setPage(p);
    }

    private static int parse(String s) {
        try { return Integer.parseInt(s.trim()); } catch (NumberFormatException e) { return 0; }
    }

    // --- Menu: a menu window of two columns, the cursor on what you last chose ----------------------

    // Display's own page (the start screen's Visual Options, here on the lower screen): open while true
    private boolean looksOpen;
    private static final String[][] LOOKS = {
        {"Original Game Boy", "Play it as it was on the Game Boy and Game Boy Color, pixel-perfect, with the Super Game Boy borders if you like."},
        {"HD Enhanced", "Widescreen HD. Continuous map, without loading."},
        {"Diorama", "The world as a little 3D model, built from the game's own pixels."},
    };

    private void showLooks() {
        Page p = new Page(W);
        Choice ch = display();
        if (ch == null) return;
        int cols = W / TILE - 4;
        int mark = p.mark();
        p.text(TILE, TILE, "VISUAL OPTIONS");
        p.divider(0, 2 * TILE, W);
        int r = 3 * TILE + 4;
        for (String l : wrap("Tap one. The top screen shows it at once in the field (the title screen is always the original).", cols)) {
            p.text(TILE, r, l);
            r += 12;
        }
        r += 4;
        p.windowAt(mark, 0, 0, W, r);
        int y = r + 4;
        long now = System.currentTimeMillis();
        for (int i = 0; i < LOOKS.length; i++) {
            final int opt = i;
            boolean on = ch.value == ch.values[i];
            mark = p.mark();
            r = y + TILE;
            if (opt == flashOpt && flashKey == ch.key && now < flashUntil) p.textInverse(2 * TILE, r, LOOKS[i][0]);
            else p.text(2 * TILE, r, LOOKS[i][0]);
            if (on) p.text(TILE, r, "▶");
            r += 14;
            for (String l : wrap(LOOKS[i][1], cols - 1)) {
                p.text(2 * TILE, r, l);
                r += 12;
            }
            r += 4;
            p.windowAt(mark, 0, y, W, r - y);
            p.tap(0, y, W, r - y, () -> choose(ch, opt));
            y = r + 4;
        }
        p.button(TILE, y + 2, W - 2 * TILE, "BACK TO SETTINGS", () -> { looksOpen = false; showMenu(); });
        y += 3 * TILE + 8;
        message(p, y, "All settings can be changed at any time in the settings menu while playing.");
        views[TAB_MENU].setPage(p);
    }

    private void showMenu() {
        if (looksOpen) { showLooks(); return; }
        Page p = new Page(W);
        // The top screen's Settings list (page_opts in app.c gives both), a window for each group: every choice on show,
        // the cursor on the one in use; a tap picks that one
        int y = 0, mark = p.mark();
        String group = "";
        long now = System.currentTimeMillis();
        for (Choice ch : choices) {
            if (!ch.group.isEmpty()) {
                if (!group.isEmpty()) y = closeGroup(p, mark, y);
                if (ch.group.equals("FOR TESTERS")) y = actions(p, y, now);
                group = ch.group;
                mark = p.mark();
                groupTop = y;
                p.text(TILE, y + TILE, group);
                p.divider(0, y + 2 * TILE, W);
                y += 3 * TILE + 6;
            }
            y = settingRow(p, y, ch, now);
        }
        if (!group.isEmpty()) y = closeGroup(p, mark, y);
        message(p, y, holdHint() + (button("flag").isEmpty() ? "" : " In Diorama, " + button("flag") + " flags a tile that looks wrong."));
        views[TAB_MENU].setPage(p);
    }

    private int groupTop;
    private int closeGroup(Page p, int mark, int y) {
        int bottom = y - ROW_GAP + TILE;
        p.windowAt(mark, 0, groupTop, W, bottom - groupTop);
        return bottom + 4;
    }

    // One row: its label in the left column (wrapped at its spaces to stay in it), its choices after (going on to another
    // line where they would run past the window's edge). A choice takes taps from halfway to the rows beside it.
    private int settingRow(Page p, int y, Choice ch, long now) {
        List<String> label = wrap(ch.label, CHOICE_X / TILE - 3);
        boolean faint = !does(ch);
        for (int k = 0; k < label.size(); k++)
            if (faint) p.textFaint(TILE, y + k * LINE_H, label.get(k));
            else p.text(TILE, y + k * LINE_H, label.get(k));
        // what each choice says, which one is in use, and what a tap does
        String[] names = ch.names;
        Runnable[] act = new Runnable[Math.max(3, names.length)];
        int on = -1;
        switch (ch.key) {
            case DwmActivity.SET_DIORAMA:                  // (its own page, the Visual Options)
                String name = "?";
                for (int i = 0; i < names.length; i++) if (ch.value == ch.values[i]) name = names[i];
                p.text(CHOICE_X, y, "▶");
                p.text(CHOICE_X + TILE, y, name);
                p.textRight(W - TILE, y, "Change");
                p.tap(0, y - 6, W, LINE_H + ROW_GAP, () -> { looksOpen = true; showMenu(); });
                return y + label.size() * LINE_H + ROW_GAP;
            case PAGE_CONTROLS:
                act[0] = () -> {
                    DwmActivity.nativeCommand(DwmActivity.CMD_CONTROLS);
                    feedback("The controls are on the top screen: choose one, then press the button you want for it.");
                };
                break;
            case PAGE_TOUCH:
                act[0] = () -> {
                    DwmActivity.nativeCommand(DwmActivity.CMD_TOUCH);
                    feedback("The touch controls' page is on the top screen.");
                };
                break;
            case PAGE_STATES: act[0] = () -> select(TAB_STATES); break;
            case PAGE_ACCOUNT:
                names = new String[] {"Open"};
                act[0] = () -> select(TAB_RA);
                break;
            case PAGE_UPDATES: act[0] = () -> Updater.checkNow(activity, this::feedback); break;
            case PAGE_FLAGS:
                names = new String[] {"Flag a tile", "Export", armedUntil[ARM_CLEAR] > now ? "Tap again" : "Clear"};
                act[0] = () -> {
                    DwmActivity.nativeCommand(DwmActivity.CMD_FLAG);
                    feedback("Flag mode: the d-pad moves the lit block, " + button("a") + " says what's wrong with it, " + button("b") + " leaves."
                            + (button("flag").isEmpty() ? "" : " " + button("flag") + " does the same.") + " Export copies your reports to send.");
                };
                act[1] = () -> feedback(FlagExport.export(activity));     // (as text on the clipboard)
                act[2] = () -> armed(ARM_CLEAR, "Tap Clear again to delete your flag reports. Export them first if you haven't sent them.",
                        () -> feedback(FlagExport.clear(activity)));
                break;
            default:
                for (int i = 0; i < names.length; i++) {
                    final int opt = i;
                    act[i] = () -> choose(ch, opt);
                    if (ch.value == ch.values[i]) on = i;
                }
        }
        // where each one goes, then its tap: the outer lines reach halfway to the rows beside them
        int[] xs = new int[names.length], line = new int[names.length];
        int x = CHOICE_X, lines = 0;
        for (int i = 0; i < names.length; i++) {
            int w = (names[i].length() + 2) * TILE;
            if (x > CHOICE_X && x + w - TILE > W - TILE) { x = CHOICE_X; lines++; }
            xs[i] = x;
            line[i] = lines;
            x += w;
        }
        int height = Math.max(label.size(), lines + 1) * LINE_H + ROW_GAP;
        for (int i = 0; i < names.length; i++) {
            int ly = y + line[i] * LINE_H;
            if (ch.key == flashKey && i == flashOpt && now < flashUntil) p.textInverse(xs[i] + TILE, ly, names[i]);
            else if (faint) p.textFaint(xs[i] + TILE, ly, names[i]);
            else p.text(xs[i] + TILE, ly, names[i]);
            if (i == on) {
                if (faint) p.textFaint(xs[i], ly, "▶");
                else p.text(xs[i], ly, "▶");
            }
            boolean last = i == names.length - 1 || line[i + 1] != line[i], first = i == 0 || line[i - 1] != line[i];
            int top = line[i] == 0 ? y - 6 : ly - 3, bottom = line[i] == lines ? y - 6 + height : ly + LINE_H - 3;
            int left = first ? xs[i] - TILE : xs[i];
            p.tap(left, top, (last ? W : xs[i + 1]) - left, bottom - top, act[i]);
        }
        y += height;
        if (ch.key == PAGE_UPDATES) {
            p.text(CHOICE_X + TILE, y - ROW_GAP, "This is " + Updater.currentVersion(activity));
            y += LINE_H;
        }
        return y;
    }

    // ACTIONS: things that happen once, as buttons; the two that leave the game ask for a second tap
    private int actions(Page p, int y, long now) {
        int mark = p.mark();
        p.text(TILE, y + TILE, "ACTIONS");
        p.divider(0, y + 2 * TILE, W);
        int by = y + 3 * TILE + 4, bw = (W - 2 * TILE - 2 * 4) / 3;
        p.button(TILE, by, bw, "SAVE GAME", () -> {
            DwmActivity.nativeCommand(DwmActivity.CMD_SAVE_NOW);
            feedback("The cartridge save (what you last saved in the game) was written to dwm.sav.");
        });
        p.button(TILE + bw + 4, by, bw, armedUntil[ARM_FILES] > now ? "TAP AGAIN" : "FILES", () -> armed(ARM_FILES,
                "Tap FILES again to close the game and manage the ROM and saves. Your place is saved first.",
                activity::openFiles));
        p.button(TILE + 2 * (bw + 4), by, bw, armedUntil[ARM_RESET] > now ? "TAP AGAIN" : "RESET", () -> armed(ARM_RESET,
                "Tap RESET again to restart the game. Anything you haven't saved in the game is lost.",
                () -> DwmActivity.nativeCommand(DwmActivity.CMD_RESET)));
        int bottom = by + 3 * TILE + 6;
        p.windowAt(mark, 0, y, W, bottom - y);
        return bottom + 4;
    }

    // a row of the Settings list (nativePageList): its key (CMD_SET's, or a PAGE_* below for one that opens or does
    // something), its choices with their values, and a sentence on each
    private static final class Choice {
        final String label, group;
        final int key, only, value;
        final String[] names, help;
        final int[] values;

        Choice(String[] f) {
            key = parse(f[0]); label = f[1]; group = f[2]; only = parse(f[3]); value = parse(f[4]);
            names = f[5].split("\\|", -1);
            String[] v = f[6].split("\\|", -1);
            help = f[7].split("\\|", -1);
            values = new int[v.length];
            for (int i = 0; i < v.length; i++) values[i] = parse(v[i]);
        }

        private Choice(Choice c, int value) {
            key = c.key; label = c.label; group = c.group; only = c.only; names = c.names; help = c.help; values = c.values;
            this.value = value;
        }

        Choice at(int now) { return new Choice(this, now); }
    }

    // app.c's rows that open or do something
    private static final int PAGE_UPDATES = -100, PAGE_FLAGS = -101, PAGE_CONTROLS = -102, PAGE_ACCOUNT = -103,
            PAGE_STATES = -104, PAGE_TOUCH = -107;
    private final List<Choice> choices = new ArrayList<>();

    private Choice display() {
        for (Choice c : choices) if (c.key == DwmActivity.SET_DIORAMA) return c;
        return null;
    }
    // whether a row does something in the display in use (only: 0 any, 1 the HD displays, 2 the original one, 3 Diorama)
    private boolean does(Choice ch) {
        Choice c = display();
        return ch.only == 0 || (ch.only == 3 ? c != null && c.value == 1 : (ch.only == 2) == isOriginal());
    }
    private boolean isOriginal() {
        Choice c = display();
        return c != null && c.value == 0;
    }

    private static final int LINE_H = 14, ROW_GAP = 6;     // a line of a setting's row, and the gap after a row (Game Boy pixels)
    private static final int CHOICE_X = 13 * TILE;         // where the choices start (a label of 10 letters, a gap of 2)
    private static final int ARM_FILES = 0, ARM_RESET = 1, ARM_CLEAR = 2;

    private String lastSettings = "";
    private int flashKey = -1, flashOpt = -1;
    private long flashUntil;
    private final long[] armedUntil = new long[3];

    // the buttons as the player set them (the Controls page), by their names on the controller used last; "" for none
    private final HashMap<String, String> buttonNames = new HashMap<>();
    private String button(String action) {
        String b = buttonNames.get(action);
        return b == null ? "" : b;
    }
    private String holdHint() {
        String[][] h = {{"rewind", "to rewind"}, {"text", "for instant text"}, {"turbo", "for turbo A"}};
        StringBuilder s = new StringBuilder();
        for (String[] a : h)
            if (!button(a[0]).isEmpty()) s.append(s.length() == 0 ? "Hold " : ", ").append(button(a[0])).append(' ').append(a[1]);
        if (s.length() > 0) s.append('.');
        if (!button("ff").isEmpty()) s.append(s.length() == 0 ? "" : " ").append(button("ff")).append(": fast forward x1.5, x2, x4, off. In a battle it turns the battles' own on and off.");
        if (!button("auto").isEmpty()) s.append(s.length() == 0 ? "" : " ").append(button("auto")).append(" turns auto battle on and off in a battle.");
        return s.toString();
    }

    // the current settings from the native side; true when they changed
    private boolean readSettings() {
        String s = DwmActivity.nativeSettings(), list = DwmActivity.nativePageList();
        if (s == null || list == null || (s + list).equals(lastSettings)) return false;
        lastSettings = s + list;
        choices.clear();
        for (String l : list.split("\n")) {
            String[] f = l.split("\t", -1);
            if (f.length >= 8) choices.add(new Choice(f));
        }
        for (String l : s.split("\n")) {
            int eq = l.indexOf('=');
            if (l.startsWith("b_") && eq > 0) buttonNames.put(l.substring(2, eq), l.substring(eq + 1));
        }
        return true;
    }

    // a choice tapped: the cursor moves at once, the option flashes, and a message says what it is now
    private void choose(Choice ch, int opt) {
        DwmActivity.nativeCommand(DwmActivity.CMD_SET + ch.key * 100 + ch.values[opt]);
        flashKey = ch.key;
        flashOpt = opt;
        flashUntil = System.currentTimeMillis() + 300;
        String only = does(ch) ? "" : ch.only == 1 ? " HD displays only." : ch.only == 2 ? " Original display only." : " Diorama only.";
        feedback(ch.label + ": " + ch.names[opt] + ". " + ch.help[opt] + only);
        // (the value moves here at once; the game's thread takes the command at its next frame)
        choices.replaceAll(c -> c.key == ch.key ? c.at(ch.values[opt]) : c);
        showMenu();
        handler.postDelayed(this::refreshMenu, 320);
    }

    private void refreshMenu() {
        if (tab != TAB_MENU) return;
        try { readSettings(); } catch (UnsatisfiedLinkError ignored) { }
        showMenu();
    }

    // an action that asks for a second tap within 3 seconds
    private void armed(int which, String ask, Runnable action) {
        long now = System.currentTimeMillis();
        if (armedUntil[which] > now) {
            armedUntil[which] = 0;
            toastView.setVisibility(View.GONE);
            action.run();
        } else {
            armedUntil[which] = now + 3000;
            feedback(ask);
            handler.postDelayed(this::refreshMenu, 3050);
        }
        showMenu();
    }

    private void feedback(String text) {
        showToast(text);
        toastUntil = System.currentTimeMillis() + 2500;
    }

    private void hideBars() {
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }
}
