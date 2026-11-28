/* SPDX-License-Identifier: GPL-3.0-or-later. MHGU Relink cloud saves. */
package com.mhgu.relink;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicReference;

import io.github.mhsave.SaveArchive;
import io.github.mhsave.SaveConverter;
import io.github.mhsave.WebDavClient;
import io.github.mhsave.ZipExporter;

/**
 * Ajustes -> Nube: copies the MHGU save to Jianguo Yun (Nutstore) and brings a cloud copy back.
 * The screen never replaces the live save: a downloaded ZIP is checked here, staged under
 * {@code MHGUCloud/pending}, and applied by {@link CloudCore#applyPending(android.content.Context)}
 * the next time the app starts. Credentials live only in SharedPreferences ("mhgu_cloud"); the password is
 * never logged and is shown masked unless the player asks to see it.
 */
public class CloudActivity extends Activity {
    private static final String PREFS = "mhgu_cloud";
    private static final String PREF_EMAIL = "email", PREF_PASSWORD = "password";
    private static final int WINE = Color.rgb(38, 18, 14), PANEL = Color.rgb(26, 12, 9);
    private static final int CREAM = Color.rgb(240, 228, 200), GOLD = Color.rgb(226, 182, 92);
    private static final int BRONZE = Color.rgb(62, 38, 22), EDGE = Color.rgb(196, 150, 70);
    private static final int ALERT = Color.rgb(255, 150, 120), DIM = Color.rgb(190, 178, 155);

    private boolean es, zh, busy, restarting;
    private SharedPreferences prefs;
    private EditText email, password;
    private CheckBox reveal;
    private TextView status, listTitle;
    private ScrollView scroll;
    private LinearLayout listBox, restoreBox, restartBox;
    private Button testButton, uploadButton, refreshButton;
    private byte[] downloaded;
    private String downloadedName;

    private final ExecutorService executor = Executors.newSingleThreadExecutor();
    private final Handler ui = new Handler(Looper.getMainLooper());

    private interface Work {
        void run() throws Exception;
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setBackgroundDrawableResource(android.R.color.black);
        int language = RecompLanguage.from(this);
        es = language == 1;
        zh = language == 2;
        prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        build();
        if (CloudCore.hasPending(FilesFolder.get(this))) {
            say(t("A restore is waiting. Restart the app to apply it.", "Hay una restauración pendiente. Reinicia la app para aplicarla.",
                    "有一份待恢复的存档，请重启应用以应用它。"), false);
            showRestart(null);
        }
    }

    // ---- screen -------------------------------------------------------------------------------------------

    private int dp(int v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private String t(String en, String spanish, String chinese) {
        return zh ? chinese : es ? spanish : en;
    }

    private TextView text(String value, int size, int color, boolean bold) {
        TextView view = new TextView(this);
        view.setText(value);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, size);
        view.setTextColor(color);
        if (bold) view.setTypeface(Typeface.DEFAULT_BOLD);
        return view;
    }

    private GradientDrawable plate(int fill) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setColor(fill);
        drawable.setStroke(dp(2), EDGE);
        drawable.setCornerRadius(dp(6));
        return drawable;
    }

    private Button action(String label) {
        Button button = new Button(this);
        button.setText(label);
        button.setAllCaps(false);
        button.setTextColor(GOLD);
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        button.setTypeface(Typeface.DEFAULT_BOLD);
        button.setBackground(plate(BRONZE));
        return button;
    }

    private EditText field(String hint, int type) {
        EditText edit = new EditText(this);
        edit.setHint(hint);
        edit.setHintTextColor(DIM);
        edit.setSingleLine(true);
        edit.setTextColor(CREAM);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        edit.setInputType(type);
        edit.setBackground(plate(PANEL));
        edit.setPadding(dp(10), dp(6), dp(10), dp(6));
        return edit;
    }

    private void addButton(LinearLayout parent, Button button) {
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        params.setMargins(0, dp(6), 0, 0);
        parent.addView(button, params);
    }

    private void build() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(12), dp(20), dp(10));
        root.setBackground(plate(WINE));

        TextView title = text("MHGU CLOUD", 20, GOLD, true);
        title.setGravity(Gravity.CENTER);
        root.addView(title);
        TextView folder = text(t("Jianguo Yun · /MH存档/MHGU", "Jianguo Yun · /MH存档/MHGU", "坚果云 · /MH存档/MHGU"),
                12, DIM, false);
        folder.setGravity(Gravity.CENTER);
        root.addView(folder);
        status = text("", 14, GOLD, true);
        status.setPadding(0, dp(6), 0, dp(6));
        root.addView(status);

        scroll = new ScrollView(this);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(content);

        content.addView(text(t("Email", "Correo", "邮箱"), 13, CREAM, true));
        email = field(t("name@example.com", "nombre@ejemplo.com", "name@example.com"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS);
        email.setText(prefs.getString(PREF_EMAIL, ""));
        content.addView(email);

        content.addView(text(t("App password", "Contraseña de aplicación", "应用密码"), 13, CREAM, true));
        password = field(t("Jianguo Yun app password", "Contraseña de aplicación de Jianguo Yun", "坚果云应用密码"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        password.setText(prefs.getString(PREF_PASSWORD, ""));
        content.addView(password);

        reveal = new CheckBox(this);
        reveal.setText(t("Show password", "Mostrar contraseña", "显示密码"));
        reveal.setTextColor(CREAM);
        reveal.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        reveal.setChecked(false);
        reveal.setOnCheckedChangeListener((button, checked) -> {
            password.setInputType(InputType.TYPE_CLASS_TEXT | (checked
                    ? InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
                    : InputType.TYPE_TEXT_VARIATION_PASSWORD));
            password.setTypeface(checked ? Typeface.MONOSPACE : Typeface.DEFAULT);
            if (checked) password.setSelection(password.getText().length());
        });
        content.addView(reveal);
        content.addView(text(t("Create it in Jianguo Yun: Account information → Security → Add app password. Only MHGU saves are handled.",
                "Créala en Jianguo Yun: Información de la cuenta → Seguridad → Añadir contraseña de aplicación. Solo se usan partidas de MHGU.",
                "在坚果云「账户信息 → 安全选项 → 添加应用密码」生成应用密码。仅处理 MHGU 存档。"), 12, DIM, false));

        testButton = action(t("Test connection", "Probar conexión", "测试连接"));
        testButton.setOnClickListener(v -> test());
        addButton(content, testButton);

        uploadButton = action(t("Upload current save", "Subir la partida actual", "上传当前存档"));
        uploadButton.setOnClickListener(v -> upload());
        addButton(content, uploadButton);

        refreshButton = action(t("Refresh cloud saves", "Actualizar la lista", "刷新云存档列表"));
        refreshButton.setOnClickListener(v -> refresh());
        addButton(content, refreshButton);

        listTitle = text("", 15, GOLD, true);
        listTitle.setPadding(0, dp(10), 0, 0);
        content.addView(listTitle);
        listBox = new LinearLayout(this);
        listBox.setOrientation(LinearLayout.VERTICAL);
        content.addView(listBox);

        restoreBox = new LinearLayout(this);
        restoreBox.setOrientation(LinearLayout.VERTICAL);
        restoreBox.setVisibility(View.GONE);
        restoreBox.setPadding(0, dp(10), 0, 0);
        content.addView(restoreBox);

        restartBox = new LinearLayout(this);
        restartBox.setOrientation(LinearLayout.VERTICAL);
        restartBox.setVisibility(View.GONE);
        restartBox.setPadding(0, dp(10), 0, 0);
        content.addView(restartBox);

        root.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        TextView hint = text(t("B or Esc: back", "B o Esc: volver", "B 或 Esc：返回"), 12, DIM, false);
        hint.setGravity(Gravity.END);
        root.addView(hint);
        setContentView(root);
    }

    private void say(String message, boolean error) {
        status.setText(message);
        status.setTextColor(error ? ALERT : GOLD);
    }

    private void setBusy(boolean value) {
        busy = value;
        View[] main = {testButton, uploadButton, refreshButton};
        for (View view : main) if (view != null) view.setEnabled(!value);
        for (LinearLayout box : new LinearLayout[]{listBox, restoreBox, restartBox}) {
            if (box == null) continue;
            for (int i = 0; i < box.getChildCount(); i++) {
                View child = box.getChildAt(i);
                if (child instanceof Button) child.setEnabled(!value);
            }
        }
    }

    // ---- jobs ---------------------------------------------------------------------------------------------

    private void run(String label, Work work, Runnable done) {
        if (busy) return;
        setBusy(true);
        say(label, false);
        executor.execute(() -> {
            try {
                work.run();
                ui.post(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    setBusy(false);
                    if (done != null) done.run();
                });
            } catch (Exception e) {
                ui.post(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    setBusy(false);
                    say(t("Failed: ", "Error: ", "失败：") + describe(e), true);
                });
            }
        });
    }

    private static String describe(Exception e) {
        String message = e.getMessage();
        return message == null || message.isEmpty() ? e.getClass().getSimpleName() : message;
    }

    private void persist() {
        prefs.edit()
                .putString(PREF_EMAIL, email.getText().toString().trim())
                .putString(PREF_PASSWORD, password.getText().toString())
                .apply();
    }

    private WebDavClient dav() throws Exception {
        return new WebDavClient(prefs.getString(PREF_EMAIL, ""), prefs.getString(PREF_PASSWORD, ""), WebDavClient.ROOT);
    }

    private void test() {
        persist();
        run(t("Testing the connection…", "Probando la conexión...", "正在测试连接…"),
                () -> dav().test(),
                () -> say(t("Connection OK.", "Conexión correcta.", "连接成功。"), false));
    }

    private void upload() {
        persist();
        final AtomicReference<String> uploaded = new AtomicReference<>();
        run(t("Preparing the upload…", "Preparando la subida...", "正在准备上传…"), () -> {
            File home = FilesFolder.get(this);
            if (CloudCore.hasPending(home)) {
                throw new java.io.IOException(t("a restore is waiting; restart before uploading",
                        "hay una restauración pendiente; reinicia antes de subir",
                        "有待恢复的存档；请先重启再上传"));
            }
            File live = new File(SaveLayout.slot(this), "system");
            byte[] save = CloudCore.read(live);
            SaveConverter.requireMhgu(save);
            if (!Arrays.equals(save, CloudCore.read(live))) {
                throw new java.io.IOException(t("the game is saving right now; try again in a moment",
                        "el juego está guardando; inténtalo de nuevo en un momento",
                        "游戏正在保存，请稍后再试"));
            }
            byte[] zip = ZipExporter.pack(save, new Date());
            uploaded.set(dav().upload(CloudCore.uploadName(System.currentTimeMillis()), zip));
        }, () -> say(t("Uploaded and read back identical: ", "Subida completada y verificada: ",
                "上传完成，回读一致：") + uploaded.get(), false));
    }

    private void refresh() {
        persist();
        final AtomicReference<List<WebDavClient.Item>> result = new AtomicReference<>();
        run(t("Reading the cloud folder…", "Leyendo la carpeta en la nube...", "正在读取云存档…"),
                () -> result.set(dav().archives()),
                () -> showList(result.get()));
    }

    private void showList(List<WebDavClient.Item> items) {
        listBox.removeAllViews();
        listTitle.setText(t("Cloud saves (", "Partidas en la nube (", "云存档（") + items.size() + ")");
        if (items.isEmpty()) {
            listBox.addView(text(t("No cloud saves yet.", "Todavía no hay partidas en la nube.", "还没有云存档。"), 14, CREAM, false));
        }
        for (WebDavClient.Item item : items) {
            Button row = action(item.name + "\n" + size(item.size) + " · " + date(item.modified));
            row.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            row.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            row.setPadding(dp(12), dp(6), dp(12), dp(6));
            row.setOnClickListener(v -> download(item));
            addButton(listBox, row);
        }
        say(t("Cloud saves: ", "Partidas en la nube: ", "云存档：") + items.size(), false);
    }

    private static String size(long bytes) {
        return bytes <= 0 ? "?" : ((bytes + 1023) / 1024) + " KB";
    }

    private static String date(String raw) {
        if (raw == null || raw.isEmpty()) return "";
        try {
            Date parsed = new SimpleDateFormat("EEE, dd MMM yyyy HH:mm:ss zzz", Locale.US).parse(raw);
            return parsed == null ? raw : new SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.US).format(parsed);
        } catch (Exception e) {
            return raw;
        }
    }

    private void download(WebDavClient.Item item) {
        persist();
        final AtomicReference<byte[]> result = new AtomicReference<>();
        run(t("Downloading and checking…", "Descargando y comprobando...", "正在下载并校验…"), () -> {
            byte[] zip = dav().download(item);
            result.set(SaveArchive.extract(zip));
        }, () -> offerRestore(item.name, result.get()));
    }

    private void offerRestore(String name, byte[] save) {
        downloaded = save;
        downloadedName = name;
        restoreBox.removeAllViews();
        restoreBox.setVisibility(View.VISIBLE);
        restoreBox.addView(text(t("Downloaded and verified: ", "Descargada y verificada: ", "已下载并校验：") + name
                + "\n" + t("Restore it the next time the app starts?",
                "¿Restaurarla la próxima vez que se abra la app?",
                "下次启动应用时恢复这份存档？"), 13, CREAM, false));
        Button restore = action(t("Restore on next start", "Restaurar al iniciar", "下次启动时恢复"));
        restore.setOnClickListener(v -> stageRestore());
        addButton(restoreBox, restore);
        Button cancel = action(t("Cancel", "Cancelar", "取消"));
        cancel.setOnClickListener(v -> {
            restoreBox.removeAllViews();
            restoreBox.setVisibility(View.GONE);
            downloaded = null;
            downloadedName = null;
        });
        addButton(restoreBox, cancel);
        restore.requestFocus();
        say(t("Cloud save verified; nothing was changed.", "Partida verificada; no se cambió nada.", "云存档已校验，未改动本地存档。"), false);
    }

    private void stageRestore() {
        final byte[] save = downloaded;
        final String name = downloadedName;
        if (save == null) return;
        run(t("Staging the restore…", "Preparando la restauración...", "正在准备恢复…"),
                () -> CloudCore.stage(this, save),
                () -> {
                    downloaded = null;
                    downloadedName = null;
                    restoreBox.removeAllViews();
                    restoreBox.setVisibility(View.GONE);
                    showRestart(name);
                    say(t("Restore staged. Restart the app to apply it.",
                            "Restauración preparada. Reinicia la app para aplicarla.",
                            "恢复已准备，请重启应用以应用。"), false);
                });
    }

    private void showRestart(String name) {
        restartBox.removeAllViews();
        restartBox.setVisibility(View.VISIBLE);
        restartBox.addView(text((name == null ? "" : name + "\n")
                + t("The save is applied before the game starts. If the game saves before you restart, the restore is cancelled for safety.",
                "La partida se aplica antes de que arranque el juego. Si el juego guarda antes de reiniciar, la restauración se cancela por seguridad.",
                "存档会在游戏启动前应用。若游戏在重启前保存，恢复会出于安全自动取消。"), 13, CREAM, false));
        Button restart = action(t("Restart now", "Reiniciar ahora", "立即重启"));
        restart.setOnClickListener(v -> restartNow());
        addButton(restartBox, restart);
        Button later = action(t("Later", "Más tarde", "稍后"));
        later.setOnClickListener(v -> finish());
        addButton(restartBox, later);
        restart.requestFocus();
    }

    private void restartNow() {
        if (busy || restarting) return;
        restarting = true;
        Intent intent = new Intent(this, PhoenixActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.putExtra(PhoenixActivity.EXTRA_PID, android.os.Process.myPid());
        startActivity(intent);
        say(t("Restarting…", "Reiniciando...", "正在重启…"), false);
        new Handler(Looper.getMainLooper()).postDelayed(() ->
                android.os.Process.killProcess(android.os.Process.myPid()), 200);
    }

    // ---- lifecycle ----------------------------------------------------------------------------------------

    @Override
    protected void onPause() {
        persist();
        super.onPause();
    }

    @Override
    public void onBackPressed() {
        if (!busy) finish();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int key = event.getKeyCode();
        if (key == KeyEvent.KEYCODE_BUTTON_B || key == KeyEvent.KEYCODE_ESCAPE) {
            if (event.getAction() == KeyEvent.ACTION_UP && !busy) finish();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    protected void onDestroy() {
        executor.shutdownNow();
        super.onDestroy();
    }
}
