package org.dwmthor;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;

// The app's front door. With the ROM already in place it opens the game straight away; otherwise
// (or when the game's Files button sends the player here) it lets them pick the ROM and import or
// export the battery save. Files go to the app's own storage (getFilesDir), where the native side
// reads them: dwm.gbc, dwm.sav, resume.state.
public class LauncherActivity extends Activity {
    static final String EXTRA_MANAGE = "manage";
    private static final int PICK_ROM = 1, PICK_SAV = 2, EXPORT_SAV = 3;
    // Dragon Warrior Monsters (USA, SGB enhanced, GBC): the dump the decomp and RetroAchievements use
    private static final String USA_MD5 = "1ca6579359f21d8e27b446f865bf6b83";

    private TextView status;
    private boolean manage;
    private Button play, exportSav;

    private File rom() { return new File(getFilesDir(), "dwm.gbc"); }
    private File sav() { return new File(getFilesDir(), "dwm.sav"); }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        manage = getIntent().getBooleanExtra(EXTRA_MANAGE, false);
        if (!manage && rom().isFile()) {
            startGame();
            return;
        }
        buildUi();
        refresh(null);
    }

    private void startGame() {
        startActivity(new Intent(this, DwmActivity.class));
        finish();
    }

    private void buildUi() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER_HORIZONTAL);
        int pad = dp(24);
        col.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("Dragon Warrior Monsters");
        title.setTextSize(26);
        title.setTextColor(Color.WHITE);
        title.setGravity(Gravity.CENTER);
        col.addView(title);

        status = new TextView(this);
        status.setTextSize(15);
        status.setTextColor(0xffc8d4e0);
        status.setGravity(Gravity.CENTER);
        status.setPadding(0, dp(12), 0, dp(20));
        col.addView(status);

        play = button(col, "Play", v -> startGame());
        button(col, "Choose ROM (.gbc)", v -> pick(PICK_ROM));
        button(col, "Import save (.sav)", v -> pick(PICK_SAV));
        exportSav = button(col, "Export save", v -> {
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("application/octet-stream");
            i.putExtra(Intent.EXTRA_TITLE, "Dragon Warrior Monsters.sav");
            startActivityForResult(i, EXPORT_SAV);
        });

        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(col);
        setContentView(scroll);
    }

    private Button button(LinearLayout parent, String text, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(320), LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(6);
        parent.addView(b, lp);
        return b;
    }

    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    private void pick(int code) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, code);
    }

    private void refresh(String message) {
        StringBuilder s = new StringBuilder();
        if (message != null) s.append(message).append("\n\n");
        if (rom().isFile()) {
            String md5 = md5(rom());
            s.append(USA_MD5.equals(md5) ? "ROM: Dragon Warrior Monsters (USA) ✓"
                    : "ROM loaded, but it is not the USA release this port was built for.\n"
                    + "It will run with the original code only, and achievements will not match.");
        } else {
            s.append("Choose your Dragon Warrior Monsters ROM to begin.\n"
                    + "It is copied into the app; the original file is left alone.");
        }
        s.append("\n");
        s.append(sav().isFile() ? "Save: " + sav().length() / 1024 + " KB" : "Save: none yet (an imported .sav is optional)");
        status.setText(s);
        play.setEnabled(rom().isFile());
        exportSav.setEnabled(sav().isFile());
    }

    @Override
    protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        try {
            if (code == PICK_ROM) {
                long n = copyIn(uri, rom(), 8 << 20);
                // a different ROM's resume point would be nonsense; the battery save stays
                new File(getFilesDir(), "resume.state").delete();
                refresh("ROM copied (" + n / 1024 + " KB).");
                // the first time, the right cartridge: straight on (the game makes what it needs
                // from it there, START_PREP in app.c)
                if (!manage && USA_MD5.equals(md5(rom()))) startGame();
            } else if (code == PICK_SAV) {
                long n = copyIn(uri, sav(), 128 << 10);
                // the resume point holds the old cartridge RAM and would win over the imported save
                new File(getFilesDir(), "resume.state").delete();
                refresh("Save imported (" + n / 1024 + " KB). The game starts from it.");
            } else if (code == EXPORT_SAV) {
                try (InputStream in = new FileInputStream(sav());
                     OutputStream out = getContentResolver().openOutputStream(uri)) {
                    copy(in, out, Long.MAX_VALUE);
                }
                refresh("Save exported.");
            }
        } catch (Exception e) {
            refresh("That did not work: " + e.getMessage());
        }
    }

    private long copyIn(Uri uri, File dest, long max) throws Exception {
        File tmp = new File(dest.getPath() + ".tmp");
        long n;
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(tmp)) {
            if (in == null) throw new Exception("could not open the file");
            n = copy(in, out, max);
        }
        if (n == 0) { tmp.delete(); throw new Exception("the file is empty"); }
        if (!tmp.renameTo(dest)) {
            dest.delete();
            if (!tmp.renameTo(dest)) throw new Exception("could not store the file");
        }
        return n;
    }

    private static long copy(InputStream in, OutputStream out, long max) throws Exception {
        byte[] buf = new byte[65536];
        long total = 0;
        for (int r; (r = in.read(buf)) > 0; ) {
            total += r;
            if (total > max) throw new Exception("the file is too big for this");
            out.write(buf, 0, r);
        }
        return total;
    }

    private static String md5(File f) {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest d = MessageDigest.getInstance("MD5");
            byte[] buf = new byte[65536];
            for (int r; (r = in.read(buf)) > 0; ) d.update(buf, 0, r);
            StringBuilder s = new StringBuilder();
            for (byte b : d.digest()) s.append(String.format("%02x", b));
            return s.toString();
        } catch (Exception e) {
            return "";
        }
    }
}
