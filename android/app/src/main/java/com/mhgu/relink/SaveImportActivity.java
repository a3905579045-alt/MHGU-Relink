package com.mhgu.relink;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;

import io.github.mhsave.SaveConverter;

/**
 * Ajustes -> Importar partida: trae el archivo system de un emulador o de otro dispositivo.
 * El juego la tiene en memoria y puede guardar en cualquier momento, así que acá no se toca la partida: el archivo elegido se
 * comprueba, queda en save_import/ y la app se reinicia. GameActivity.prepareFiles lo aplica con applyPending, antes de que
 * arranque el juego: guarda una copia de la partida actual en MHGURecomp/save_backups y reemplaza system y system_backup.
 */
public class SaveImportActivity extends Activity {
    private static final String TAG = "MHGU";
    private static final int PICK = 1;
    private static final int WINE = Color.rgb(38, 18, 14), PANEL = Color.rgb(26, 12, 9), CREAM = Color.rgb(240, 228, 200);
    private static final int GOLD = Color.rgb(226, 182, 92), BRONZE = Color.rgb(62, 38, 22), EDGE = Color.rgb(196, 150, 70);
    private static final int ALERT = Color.rgb(255, 150, 120);
    // (the save's size is fixed; the same mark at +0x14 in saves from the game on a console, yuzu and this port)
    private static final int SIZE = 5159100, SIZE_XX = 4726152, MARK_AT = 0x14;
    private static final byte[] MARK = {0x74, (byte) 0xee, (byte) 0xb2, 0x36};

    private boolean es, zh, ready, committed;
    private TextView status;
    private Button main, leave;

    static File home(Context c) {
        return FilesFolder.get(c);  // (la carpeta de archivos elegida, o la propia de la app)
    }
    private static File importDir(Context c) { return new File(home(c), "save_import"); }
    private File tmpFile() { return new File(importDir(this), "system.tmp"); }

    private static void copy(File from, File to) throws IOException {
        try (FileInputStream in = new FileInputStream(from); FileOutputStream out = new FileOutputStream(to)) {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    /** Before the game starts: the save chosen last time takes the place of the current one, which is kept in a copy. */
    static void applyPending(Context c) {
        File pending = new File(importDir(c), "system");
        if (!pending.exists()) return;
        File saves = SaveLayout.slot(c);
        File[] now = {new File(saves, "system_backup"), new File(saves, "system")};
        try {
            if (!saves.isDirectory() && !saves.mkdirs()) throw new IOException("no save folder");
            if (now[1].exists()) {
                String stamp = new SimpleDateFormat("yyyy-MM-dd_HH-mm-ss", Locale.US).format(new Date());
                File keep = new File(home(c), "MHGURecomp/save_backups/" + stamp);
                if (!keep.mkdirs()) throw new IOException("no backup folder");
                for (File f : now) if (f.exists()) copy(f, new File(keep, f.getName()));
                Log.i(TAG, "save import: the old save is in " + keep);
            }
            byte[] incoming = Files.readAllBytes(pending.toPath());
            byte[] converted;
            if (incoming.length == SIZE_XX) {
                File live = new File(saves, "system");
                if (!live.isFile()) throw new IOException("MHXX import needs a current MHGU save as template");
                byte[] template = Files.readAllBytes(live.toPath());
                SaveConverter.requireMhgu(template);
                converted = SaveConverter.toSwitch(incoming, template);
                Log.i(TAG, "save import: converted MHXX to MHGU");
            } else {
                SaveConverter.requireMhgu(incoming);
                converted = incoming;
            }
            File tmp = new File(saves, "system.import");
            for (File to : now) {
                Files.write(tmp.toPath(), converted);
                if (!tmp.renameTo(to) && !(to.delete() && tmp.renameTo(to))) throw new IOException("can't replace " + to);
            }
            if (!pending.delete()) Log.w(TAG, "save import: pending file stays");
            Log.i(TAG, "save import: done");
        } catch (IOException e) {  // (the chosen save stays pending, and the next start tries again)
            Log.e(TAG, "save import: " + e);
        }
    }

    // ---- the screen
    private int dp(int v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private TextView text(String s, int size, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, size);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private GradientDrawable plate(int fill) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setStroke(dp(2), EDGE);
        d.setCornerRadius(dp(6));
        return d;
    }

    private Button button(String s, boolean bold) {
        Button b = new Button(this);
        b.setText(s);
        b.setAllCaps(false);
        b.setTextColor(bold ? GOLD : CREAM);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        if (bold) b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(plate(BRONZE));
        b.setPadding(dp(18), 0, dp(18), 0);
        return b;
    }

    private LinearLayout column(String title, String body, boolean framed) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        if (framed) {
            c.setBackground(plate(PANEL));
            c.setPadding(dp(14), dp(10), dp(14), dp(10));
        } else {
            c.setPadding(dp(18), 0, 0, 0);
        }
        c.addView(text(title, 13, GOLD, true));
        TextView t = text(body, 13, CREAM, false);
        t.setPadding(0, dp(4), 0, 0);
        t.setLineSpacing(dp(1), 1);
        c.addView(t);
        return c;
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        int language = RecompLanguage.from(this);
        es = language == 1;
        zh = language == 2;
        int pad = dp(14);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(pad * 2, dp(8), pad * 2, dp(6));

        TextView title = text(zh ? "导入存档" : es ? "IMPORTAR PARTIDA" : "IMPORT A SAVE", 20, GOLD, true);
        title.setGravity(Gravity.CENTER);
        page.addView(title);
        TextView intro = text(zh ? "从模拟器或其他设备导入你的存档。"
                                 : es ? "Trae tu partida desde un emulador o desde otro dispositivo."
                                 : "Bring your save from an emulator or another device.", 14, CREAM, false);
        intro.setGravity(Gravity.CENTER);
        intro.setPadding(0, dp(2), 0, dp(8));
        page.addView(intro);

        LinearLayout columns = new LinearLayout(this);
        columns.setOrientation(LinearLayout.HORIZONTAL);
        columns.addView(column(zh ? "应该选择哪个文件" : es ? "QUÉ ARCHIVO ELEGIR" : "WHICH FILE TO CHOOSE", zh
                ? "选择名为 system 的文件：MHGU 约 5 MB，3DS MHXX 约 4.7 MB。\n"
                  + "• Ryujinx：右键点击游戏，选择“打开用户存档目录”（Open User Save Directory）。\n"
                  + "• yuzu：右键点击游戏，选择“打开存档位置”（Open Save Data Location）。\n"
                  + "将此文件复制到本设备，例如“下载”文件夹。"
                : es ? "Es el archivo system: MHGU de unos 5 MB o 3DS MHXX de unos 4,7 MB.\n"
                  + "• Ryujinx: clic derecho en el juego, Open User Save Directory.\n"
                  + "• yuzu: clic derecho en el juego, Open Save Data Location.\n"
                  + "Cópialo aquí, por ejemplo a Descargas."
                : "It is the file named system: about 5 MB for MHGU or 4.7 MB for 3DS MHXX.\n"
                  + "• Ryujinx: right-click the game, Open User Save Directory.\n"
                  + "• yuzu: right-click the game, Open Save Data Location.\n"
                  + "Copy it here, for example to Downloads.", true),
                new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        columns.addView(column(zh ? "导入后会发生什么" : es ? "QUÉ VA A PASAR" : "WHAT WILL HAPPEN", zh
                ? "• 本设备上的全部角色都会被替换。\n"
                  + "• 当前存档会备份到 MHGURecomp/save_backups。\n"
                  + "• 游戏将重新启动，请先保存需要保留的进度。"
                : es ? "• Se reemplazan todos los personajes de este dispositivo.\n"
                  + "• Tu partida actual queda guardada en una copia, en MHGURecomp/save_backups.\n"
                  + "• El juego se reinicia: guarda antes lo que no quieras perder."
                : "• All the characters on this device are replaced.\n"
                  + "• Your current save is kept in a copy, in MHGURecomp/save_backups.\n"
                  + "• The game restarts: save first if you have progress to keep.", false),
                new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        page.addView(columns);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(page);
        LinearLayout whole = new LinearLayout(this);
        whole.setOrientation(LinearLayout.VERTICAL);
        whole.setBackgroundColor(WINE);
        whole.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
        status = text("", 14, GOLD, false);
        status.setGravity(Gravity.CENTER);
        status.setPadding(pad * 2, dp(4), pad * 2, dp(4));
        status.setVisibility(android.view.View.GONE);  // (no room to lose on a 4:3 screen until there is a message)
        whole.addView(status);

        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER);
        row.setPadding(0, 0, 0, dp(10));
        main = button(zh ? "选择文件" : es ? "Elegir archivo" : "Choose file", true);
        main.setOnClickListener(v -> { if (ready) confirm(); else openPicker(); });
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(46));
        size.setMargins(dp(8), 0, dp(8), 0);
        row.addView(main, size);
        leave = button(zh ? "取消" : es ? "Cancelar" : "Cancel", false);
        leave.setOnClickListener(v -> finish());
        LinearLayout.LayoutParams size2 = new LinearLayout.LayoutParams(dp(120), dp(46));
        size2.setMargins(dp(8), 0, dp(8), 0);
        row.addView(leave, size2);
        whole.addView(row);
        whole.setOnApplyWindowInsetsListener((v, insets) -> {  // (the buttons stay above the system's bar)
            v.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(), insets.getSystemWindowInsetRight(),
                    insets.getSystemWindowInsetBottom());
            return insets;
        });
        setContentView(whole);
        main.requestFocus();  // (a console's pad: A presses it)
    }

    private void say(String s, boolean bad) {
        status.setTextColor(bad ? ALERT : GOLD);
        status.setText(s);
        status.setVisibility(android.view.View.VISIBLE);
    }

    private void openPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, PICK);
        } catch (ActivityNotFoundException e) {
            say(zh ? "此设备没有可用的文件选择器。" : es ? "Este dispositivo no tiene selector de archivos." : "This device has no file picker.", true);
        }
    }

    @Override
    protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        if (code != PICK || result != RESULT_OK || data == null || data.getData() == null) return;
        check(data.getData());
    }

    /** Copies the chosen file here (a picked document can only be read through its provider) and looks at it. */
    private void check(Uri uri) {
        ready = false;
        main.setEnabled(false);
        leave.setEnabled(false);
        say(zh ? "正在检查存档…" : es ? "Revisando la partida..." : "Checking the save...", false);
        new Thread(() -> {
            String wrong = problem(uri);
            runOnUiThread(() -> {
                main.setEnabled(true);
                leave.setEnabled(true);
                if (wrong != null) {
                    tmpFile().delete();
                    say(wrong, true);
                    main.setText(zh ? "选择文件" : es ? "Elegir archivo" : "Choose file");
                    return;
                }
                ready = true;
                say(zh ? "存档检查通过（MHXX 会在导入时转换）。继续操作将替换本设备上的存档。"
                       : es ? "Partida correcta (MHXX se convierte al importar). Al continuar reemplaza la de este dispositivo."
                       : "The save is good (MHXX is converted during import). Going on replaces the one on this device.", false);
                main.setText(zh ? "导入并重启" : es ? "Importar y reiniciar" : "Import and restart");
                main.requestFocus();
            });
        }).start();
    }

    private String problem(Uri uri) {
        File dir = importDir(this);
        if (!dir.isDirectory() && !dir.mkdirs()) return zh ? "无法准备应用文件夹。" : es ? "No se pudo preparar la carpeta de la app." : "The app's folder could not be prepared.";
        byte[] head = new byte[MARK_AT + MARK.length];
        long total = 0;
        try (InputStream in = getContentResolver().openInputStream(uri); FileOutputStream out = new FileOutputStream(tmpFile())) {
            if (in == null) throw new IOException("no stream");
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) {
                if (total < head.length) System.arraycopy(buf, 0, head, (int) total, Math.min(n, head.length - (int) total));
                total += n;
                if (total > Math.max(SIZE, SIZE_XX)) break;  // (too big already)
                out.write(buf, 0, n);
            }
        } catch (IOException | SecurityException e) {
            Log.e(TAG, "save import: " + e);
            return zh ? "无法读取该文件。请将它复制到本设备的存储空间后重试。"
                      : es ? "No se pudo leer ese archivo. Cópialo a la memoria del dispositivo y vuelve a intentarlo."
                      : "That file could not be read. Copy it to the device's storage and try again.";
        }
        boolean gu = total == SIZE && Arrays.equals(Arrays.copyOfRange(head, MARK_AT, MARK_AT + MARK.length), MARK);
        boolean xx = total == SIZE_XX;
        if (!gu && !xx)
            return zh ? "该文件不是 MHGU 或 MHXX 存档。请选择名为 system 的文件。"
                      : es ? "Ese archivo no es una partida de MHGU ni MHXX. Elige el archivo llamado system."
                      : "That file is not an MHGU or MHXX save. Choose the file named system.";
        return null;
    }

    private void confirm() {
        File pending = new File(importDir(this), "system");
        pending.delete();
        if (!tmpFile().renameTo(pending)) {
            say(zh ? "无法准备存档，未作任何更改。" : es ? "No se pudo preparar la partida. No se cambió nada." : "The save could not be prepared. Nothing was changed.", true);
            return;
        }
        committed = true;
        main.setEnabled(false);
        leave.setEnabled(false);
        say(zh ? "正在重启…" : es ? "Reiniciando..." : "Restarting...", false);
        Intent intent = new Intent(this, PhoenixActivity.class);  // (waits for this process, then opens the app again)
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.putExtra(PhoenixActivity.EXTRA_PID, Process.myPid());
        startActivity(intent);
        // (killed: the game is paused behind this screen, and must not get to save over what comes next)
        new Handler(Looper.getMainLooper()).postDelayed(() -> Process.killProcess(Process.myPid()), 200);
    }

    @Override
    protected void onDestroy() {
        if (!committed) tmpFile().delete();
        super.onDestroy();
    }
}
