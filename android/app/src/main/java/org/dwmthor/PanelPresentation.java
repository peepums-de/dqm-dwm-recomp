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

        FrameLayout root = new FrameLayout(getContext());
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

    private int pageArg(int page) { return page == DwmActivity.PAGE_BREED ? breedPedigree : -1; }

    private void requestPage() {
        int page = TAB_PAGE[tab];
        if (page >= 0) DwmActivity.nativePanelRequest(page, pageArg(page));
    }

    private void refresh() {
        if (GameUi.load()) {
            silhouettes.clear();
            getWindow().getDecorView().setBackgroundColor(GameUi.cream);
            tabsView.invalidate();
            toastView.invalidate();
            for (TileView v : views) v.invalidate();
        }
        String toasts = DwmActivity.nativeTakeToasts();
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
        followFloor();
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
            p.text(TILE, r, "PARENTS: " + m.dad + " & " + m.mom);
            r += 12;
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
        int cell = (W - 2 * TILE) / 4;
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
            for (int i = 0; i < list.size(); i++) {
                String[] f = list.get(i);
                boolean own = f[4].equals("1");
                int cx = TILE + (i % 4) * cell, cy = r + (i / 4) * 40;
                int sp = parse(f[1]);
                p.sprite(cx + (cell - 24) / 2, cy, own ? avatar(sp) : silhouette(sp), false);
                String name = own ? f[2] : "?????";
                if (name.length() > cell / TILE) name = name.substring(0, cell / TILE);
                p.textCentre(cx, cell, cy + 26, name);
            }
            int bottom = r + ((list.size() + 3) / 4) * 40 + 4;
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
            p.text(7 * TILE, r + 6, f[2] + (f[5].equals("F") ? GameUi.FEMALE : GameUi.MALE));
            p.text(7 * TILE, r + 18, f[3] + " " + LV + ":" + f[4]);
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
    private final long[] slotArmedUntil = new long[DwmActivity.STATE_SLOTS + 1];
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

    private void showStates() {
        long now = System.currentTimeMillis();
        StringBuilder stamp = new StringBuilder();
        java.io.File dir = activity.getFilesDir();
        for (int n = 0; n <= DwmActivity.STATE_SLOTS; n++) {
            if (slotArmedUntil[n] != 0 && now > slotArmedUntil[n]) slotArmedUntil[n] = 0;
            String base = n == 0 ? "resume" : "state" + n;
            stamp.append(new java.io.File(dir, base + ".state").lastModified()).append(',')
                 .append(new java.io.File(dir, base + ".thumb").lastModified()).append(',')
                 .append(slotArmedUntil[n] != 0).append(';');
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
        try { readSettings(); } catch (UnsatisfiedLinkError ignored) { }   // (the buttons' names)
        Page p = new Page(W);
        int y = message(p, 0, holdHint() + " A slot keeps the game exactly as it is now, apart from your in-game save.") + 4;
        int tw = THUMB_W / 2, th = THUMB_H / 2;
        for (int n = 0; n <= DwmActivity.STATE_SLOTS; n++) {
            final int slot = n;
            int h = th + 2 * TILE;
            p.window(0, y, W, h);
            p.picture(TILE, y + TILE, tw, th, slotThumb[n]);
            int x = TILE + tw + TILE;
            p.text(x, y + TILE, n == 0 ? "WHERE YOU LEFT OFF" : "SLOT " + n);
            p.text(x, y + TILE + 14, slotWhen[n]);
            p.button(x, y + h - 4 * TILE, 9 * TILE, "LOAD", () -> DwmActivity.nativeCommand(DwmActivity.CMD_SLOT_LOAD + slot));
            if (n > 0)
                p.button(x + 10 * TILE, y + h - 4 * TILE, 12 * TILE, slotArmedUntil[n] != 0 ? "AGAIN?" : "SAVE", () -> saveSlot(slot));
            y += h + 4;
        }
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
            default: state = "Not signed in. Achievements are casual (softcore) only.";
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
        {"ORIGINAL GAMEBOY", "Play it as it was on the Gameboy and Gameboy Color, pixel-perfect, with the Super Gameboy borders if you like."},
        {"HD ENHANCED", "Widescreen HD. Continuous map, without loading."},
        {"HD-2D (EXPERIMENTAL)", "A tilted 3D view, the world built from the original sprites. Still in progress: textures and shapes are not finished."},
    };

    private void showLooks() {
        Page p = new Page(W);
        Choice ch = CHOICES[0];
        Integer cur = settingValues.get(ch.key);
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
            boolean on = cur != null && cur == ch.values[i];
            mark = p.mark();
            r = y + TILE;
            if (opt == flashOpt && flashRow == 0 && now < flashUntil) p.textInverse(2 * TILE, r, LOOKS[i][0]);
            else p.text(2 * TILE, r, LOOKS[i][0]);
            if (on) p.text(TILE, r, "▶");
            r += 14;
            for (String l : wrap(LOOKS[i][1], cols - 1)) {
                p.text(2 * TILE, r, l);
                r += 12;
            }
            r += 4;
            p.windowAt(mark, 0, y, W, r - y);
            p.tap(0, y, W, r - y, () -> choose(0, opt));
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
        // SETTINGS: every choice on show, the cursor on the one in use; a tap picks that one
        int mark = p.mark();
        p.text(TILE, TILE, "SETTINGS");
        p.divider(0, 2 * TILE, W);
        int y = 3 * TILE + 6;
        long now = System.currentTimeMillis();
        // each row: its label in the left column (wrapped at its spaces to stay in it), its choices
        // after (going on to another line where they would run past the window's edge)
        int labelCols = CHOICE_X / TILE - 3;
        for (int r = 0; r < CHOICES.length; r++) {
            Choice ch = CHOICES[r];
            Integer cur = settingValues.get(ch.key);
            List<String> label = wrap(ch.label, labelCols);
            for (int k = 0; k < label.size(); k++) p.text(TILE, y + k * LINE_H, label.get(k));
            if (r == 0) {
                // Display: what's in use, and a tap opens its own page (the Visual Options)
                String name = "?";
                for (int i = 0; i < ch.names.length; i++) if (cur != null && cur == ch.values[i]) name = ch.names[i];
                p.text(CHOICE_X, y, "▶");
                p.text(CHOICE_X + TILE, y, name);
                p.textRight(W - TILE, y, "CHANGE");
                p.tap(0, y - (LINE_H - TILE) / 2, W, LINE_H, () -> { looksOpen = true; showMenu(); });
                y += Math.max(label.size(), 1) * LINE_H + ROW_GAP;
                continue;
            }
            int x = CHOICE_X, line = 0;
            for (int i = 0; i < ch.names.length; i++) {
                final int row = r, opt = i;
                boolean on = cur != null && cur == ch.values[i];
                int w = (ch.names[i].length() + 2) * TILE;
                if (x > CHOICE_X && x + w > W - TILE) { x = CHOICE_X; line++; }
                int ly = y + line * LINE_H;
                if (row == flashRow && opt == flashOpt && now < flashUntil) p.textInverse(x + TILE, ly, ch.names[i]);
                else p.text(x + TILE, ly, ch.names[i]);
                if (on) p.text(x, ly, "▶");
                boolean last = i == ch.names.length - 1 || x + w + (ch.names[i + 1].length() + 2) * TILE > W - TILE;
                p.tap(x, ly - (LINE_H - TILE) / 2, last ? W - x : w, LINE_H, () -> choose(row, opt));
                x += w;
            }
            y += Math.max(label.size(), line + 1) * LINE_H + ROW_GAP;
        }
        p.windowAt(mark, 0, 0, W, y - 6 + TILE);
        y += TILE + 4 - 6;

        // ACTIONS: things that happen once, as buttons; the two that leave the game ask for a second tap
        mark = p.mark();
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
        by += 3 * TILE + 4;
        p.button(TILE, by, W - 2 * TILE, "FLAG A TILE (HD-2D)", () -> {
            DwmActivity.nativeCommand(DwmActivity.CMD_FLAG);
            feedback("Flag mode: the d-pad moves the lit block, " + button("a") + " says what's wrong with it, " + button("b") + " leaves."
                    + (button("flag").isEmpty() ? "" : " " + button("flag") + " does the same.") + " EXPORT FLAGS copies your reports to send.");
        });
        by += 3 * TILE + 4;
        p.button(TILE, by, W - 2 * TILE, "CONTROLS", () -> {
            DwmActivity.nativeCommand(DwmActivity.CMD_CONTROLS);
            feedback("The controls are on the top screen: choose one, then press the button you want for it.");
        });
        // the flag reports as text on the clipboard, for a tester to paste to the developer (FlagExport)
        by += 3 * TILE + 4;
        int hw = (W - 2 * TILE - 4) / 2;
        p.button(TILE, by, hw, "EXPORT FLAGS", () -> feedback(FlagExport.export(activity)));
        p.button(TILE + hw + 4, by, hw, armedUntil[ARM_CLEAR] > now ? "TAP AGAIN" : "CLEAR FLAGS", () -> armed(ARM_CLEAR,
                "Tap CLEAR FLAGS again to delete your flag reports. Export them first if you haven't sent them.",
                () -> feedback(FlagExport.clear(activity))));
        int bottom = by + 3 * TILE + 6;
        p.windowAt(mark, 0, y, W, bottom - y);
        y = bottom + 4;

        // UPDATES: the version installed, and a check of the port's releases now (Updater)
        mark = p.mark();
        p.text(TILE, y + TILE, "UPDATES");
        p.divider(0, y + 2 * TILE, W);
        p.text(TILE, y + 3 * TILE + 6, "VERSION " + Updater.currentVersion(activity));
        by = y + 5 * TILE;
        p.button(TILE, by, W - 2 * TILE, "CHECK FOR UPDATES", () -> Updater.checkNow(activity, this::feedback));
        bottom = by + 3 * TILE + 6;
        p.windowAt(mark, 0, y, W, bottom - y);
        y = bottom + 4;
        y = message(p, y, "FILTER: GBC is the GBC's colours, GRID adds the gaps between its pixels, SCREEN draws its pixels' stripes.") + 4;
        message(p, y, holdHint() + (button("flag").isEmpty() ? "" : " In HD-2D, " + button("flag") + " flags a tile that looks wrong."));
        views[TAB_MENU].setPage(p);
    }

    // a setting with its choices: the label, the nativeSettings key, its CMD_SET key, and the values
    private static final class Choice {
        final String label, key, title;
        final int setKey;
        final String[] names, spoken;
        final int[] values;

        Choice(String label, String key, int setKey, String title, String[] names, String[] spoken, int[] values) {
            this.label = label; this.key = key; this.setKey = setKey; this.title = title;
            this.names = names; this.spoken = spoken; this.values = values;
        }
    }

    private static final Choice[] CHOICES = {
        new Choice("DISPLAY", "hd2d", DwmActivity.SET_HD2D, "Display",
                new String[] {"ORIGINAL", "HD ENHANCED", "HD-2D"},
                new String[] {"original Gameboy: its own picture", "the whole map, wide, no pause between screens",
                        "the field in 3D (work in progress)"}, new int[] {0, 2, 1}),
        new Choice("STATUS", "party_cards", DwmActivity.SET_CARDS, "Status (HD displays)",
                new String[] {"CLASSIC BAR", "CARDS"},
                new String[] {"the game's bar: level, HP and MP", "a card for each monster on the right"},
                new int[] {0, 1}),
        new Choice("MINIMAP", "minimap", DwmActivity.SET_MINIMAP, "Minimap (gate floors)",
                new String[] {"OFF", "ON"}, new String[] {"off", "a small map in the lower right"}, new int[] {0, 1}),
        new Choice("MENUS", "menus", DwmActivity.SET_MENUS, "Menus (HD displays)",
                new String[] {"GAME", "PANELS", "COMPACT"},
                new String[] {"the game's own windows", "dark panels where the game has them",
                        "smaller, the field menu in the top left"}, new int[] {0, 1, 2}),
        new Choice("MENU PARTY", "menu_party", DwmActivity.SET_MENU_PARTY, "Field menu's party panel (HD displays)",
                new String[] {"HIDDEN", "SHOWN"}, new String[] {"hidden", "shown"}, new int[] {0, 1}),
        new Choice("ITEM LIST", "item_list", DwmActivity.SET_ITEM_LIST, "Item list",
                new String[] {"GAME", "WHOLE BAG"},
                new String[] {"the game's five a page", "the whole bag at once, with ways to sort it"}, new int[] {0, 1}),
        new Choice("RUN", "run", DwmActivity.SET_RUN, "Hold B to run",
                new String[] {"OFF", "ON"}, new String[] {"off", "on"}, new int[] {0, 1}),
        new Choice("SEAMLESS", "seamless", DwmActivity.SET_SEAMLESS, "Seamless map (HD displays)",
                new String[] {"OFF", "ON"}, new String[] {"off: a pause at each screen's edge", "on: no pause, people kept"},
                new int[] {0, 1}),
        new Choice("START SCREEN", "start_screen", DwmActivity.SET_START_SCREEN, "Start screen at launch",
                new String[] {"OFF", "ON"}, new String[] {"off: straight back where you left off", "on: Continue, New game, Settings"},
                new int[] {0, 1}),
        new Choice("MENU COLOURS", "night_menus", DwmActivity.SET_NIGHT_MENUS, "Menu colours (HD displays)",
                new String[] {"GAME", "NIGHT"}, new String[] {"the game's cream and black", "dark panels, light letters"},
                new int[] {0, 1}),
        new Choice("FAST FWD", "ff", DwmActivity.SET_FF, "Fast forward outside battles",
                new String[] {"OFF", "x1.5", "x2", "x4"}, new String[] {"off", "1.5 times", "2 times", "4 times"}, new int[] {0, 3, 4, 8}),   // (in halves)
        new Choice("IN BATTLES", "ff_battle", DwmActivity.SET_FF_BATTLE, "Fast forward in battles",
                new String[] {"OFF", "ON"}, new String[] {"off", "on"}, new int[] {0, 1}),
        new Choice("BATTLE FAST FWD", "ff_speed", DwmActivity.SET_FF_SPEED, "Fast forward's speed in battles",
                new String[] {"x2", "x3", "x4", "x8"}, new String[] {"2 times", "3 times", "4 times", "8 times"},
                new int[] {2, 3, 4, 8}),
        new Choice("FILTER", "filter", DwmActivity.SET_FILTER, "Screen filter",
                new String[] {"OFF", "GBC", "GRID", "SCREEN"},
                new String[] {"off", "GBC colours", "GBC colours and LCD grid", "GBC screen"}, new int[] {0, 1, 2, 3}),
        new Choice("SIZE", "integer_scale", DwmActivity.SET_SCALE, "Size",
                new String[] {"FILL", "PIXEL"}, new String[] {"fill the screen", "pixel-perfect"}, new int[] {0, 1}),
        new Choice("PIXELS", "smooth", DwmActivity.SET_SMOOTH, "Pixels",
                new String[] {"SHARP", "SMOOTH"}, new String[] {"sharp", "smooth"}, new int[] {0, 1}),
        new Choice("SGB BORDER", "sgb_border", DwmActivity.SET_BORDER, "Super Game Boy border",
                new String[] {"OFF", "ON"}, new String[] {"off", "on"}, new int[] {0, 1}),
        new Choice("SHOW FPS", "show_fps", DwmActivity.SET_FPS, "Frame rate",
                new String[] {"OFF", "ON"}, new String[] {"hidden", "shown"}, new int[] {0, 1}),
        new Choice("FAST TEXT", "instant_text", DwmActivity.SET_INSTANT, "Instant text",
                new String[] {"HOLD", "ALWAYS"}, new String[] {"while its button is held", "always"}, new int[] {0, 1}),
        new Choice("RECORD", "record_play", DwmActivity.SET_RECORD, "Recording play for tests",
                new String[] {"OFF", "ON"}, new String[] {"off", "on"}, new int[] {0, 1}),
    };
    private static final int LINE_H = 14, ROW_GAP = 6;     // a line of a setting's row, and the gap after a row (Game Boy pixels)
    private static final int CHOICE_X = 13 * TILE;         // where the choices start (a label of 10 letters, a gap of 2)
    private static final int ARM_FILES = 0, ARM_RESET = 1, ARM_CLEAR = 2;

    private final HashMap<String, Integer> settingValues = new HashMap<>();
    private String lastSettings = "";
    private int flashRow = -1, flashOpt = -1;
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
        String s = DwmActivity.nativeSettings();
        if (s == null || s.equals(lastSettings)) return false;
        lastSettings = s;
        for (String l : s.split("\n")) {
            int eq = l.indexOf('=');
            if (l.startsWith("b_") && eq > 0) buttonNames.put(l.substring(2, eq), l.substring(eq + 1));
            else if (eq > 0) settingValues.put(l.substring(0, eq), parse(l.substring(eq + 1)));
        }
        return true;
    }

    // a choice tapped: the cursor moves at once, the option flashes, and a message says what it is now
    private void choose(int row, int opt) {
        Choice ch = CHOICES[row];
        settingValues.put(ch.key, ch.values[opt]);
        DwmActivity.nativeCommand(DwmActivity.CMD_SET + ch.setKey * 100 + ch.values[opt]);
        flashRow = row;
        flashOpt = opt;
        flashUntil = System.currentTimeMillis() + 300;
        feedback(ch.title + ": " + ch.spoken[opt] + ".");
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
