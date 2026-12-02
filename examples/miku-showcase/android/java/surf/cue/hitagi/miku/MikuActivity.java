package surf.cue.hitagi.miku;

import android.app.NativeActivity;
import android.content.Context;
import android.graphics.Insets;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.text.Editable;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.WindowInsets;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;
import java.nio.charset.StandardCharsets;

public class MikuActivity extends NativeActivity {
    private static final int IME_KIND_START  = 0;
    private static final int IME_KIND_UPDATE = 1;
    private static final int IME_KIND_COMMIT = 2;
    private static final int IME_KIND_END    = 3;
    private static final int IME_KIND_KEY    = 4;
    private static final int IME_KIND_BLUR   = 5;

    private static final int IME_KEY_BACKSPACE = 1;
    private static final int IME_KEY_DELETE    = 2;
    private static final int IME_KEY_ENTER     = 3;
    private static final int IME_KEY_LEFT      = 4;
    private static final int IME_KEY_RIGHT     = 5;
    private static final int IME_KEY_ESCAPE    = 6;

    private HitagiImeView mImeView;
    private boolean       mImeActive       = false;
    private int           mLastImeHeightPx = -1;

    private static native void nativeOnHitagiImeEvent(int kind, byte[] utf8Text, int caret, int keyCode);
    private static native void nativeOnHitagiImeHeight(int heightPx);

    private static void emitImeEvent(int kind, String text, int caret, int keyCode) {
        try {
            final byte[] bytes = (text != null && !text.isEmpty()) ? text.getBytes(StandardCharsets.UTF_8) : null;
            nativeOnHitagiImeEvent(kind, bytes, caret, keyCode);
        } catch (UnsatisfiedLinkError ignored) {
        }
    }

    private void reportImeHeightPx(int heightPx) {
        final int clamped = Math.max(0, heightPx);
        final int prev    = mLastImeHeightPx;
        if (clamped == prev) {
            return;
        }
        mLastImeHeightPx = clamped;
        try {
            nativeOnHitagiImeHeight(clamped);
        } catch (UnsatisfiedLinkError ignored) {
        }
        // User dismissed the soft keyboard (Back gesture or keyboard collapse button): blur the in-app TextField.
        if (prev > 0 && clamped == 0 && mImeActive) {
            mImeActive = false;
            if (mImeView != null) {
                mImeView.commitPendingAndReset();
                mImeView.clearFocus();
            }
            emitImeEvent(IME_KIND_BLUR, null, 0, 0);
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        ensureImeView();
        installImeHeightObserver();
    }

    private void ensureImeView() {
        if (mImeView != null) {
            return;
        }
        mImeView = new HitagiImeView(this);
        final FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(1, 1);
        addContentView(mImeView, lp);
    }

    private void installImeHeightObserver() {
        final View decor = getWindow() != null ? getWindow().getDecorView() : null;
        if (decor == null) {
            return;
        }
        if (Build.VERSION.SDK_INT >= 30) {
            decor.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
                @Override
                public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                    final Insets ime = insets.getInsets(WindowInsets.Type.ime());
                    reportImeHeightPx(ime.bottom);
                    return v.onApplyWindowInsets(insets);
                }
            });
        }
        decor.getViewTreeObserver().addOnGlobalLayoutListener(new ViewTreeObserver.OnGlobalLayoutListener() {
            @Override
            public void onGlobalLayout() {
                if (Build.VERSION.SDK_INT >= 30) {
                    final WindowInsets wi = decor.getRootWindowInsets();
                    if (wi != null) {
                        reportImeHeightPx(wi.getInsets(WindowInsets.Type.ime()).bottom);
                        return;
                    }
                }
                final Rect r = new Rect();
                decor.getWindowVisibleDisplayFrame(r);
                final int totalH = decor.getHeight();
                final int diff   = totalH - r.bottom;
                reportImeHeightPx(diff > (totalH * 15 / 100) ? diff : 0);
            }
        });
    }

    // Invoked from C++ AndroidPlatformHost::SetTextInputSession via JNI.
    public void setHitagiImeActive(final boolean active) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                ensureImeView();
                mImeActive = active;
                final InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
                if (active) {
                    mImeView.resetEditorBuffer();
                    mImeView.requestFocus();
                    if (imm != null) {
                        imm.restartInput(mImeView);
                        imm.showSoftInput(mImeView, InputMethodManager.SHOW_IMPLICIT);
                    }
                    // Retry once after frame attach in case the view just gained focus.
                    mImeView.postDelayed(new Runnable() {
                        @Override
                        public void run() {
                            if (mImeActive && mImeView != null) {
                                mImeView.requestFocus();
                                final InputMethodManager imm2 = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
                                if (imm2 != null) {
                                    imm2.showSoftInput(mImeView, InputMethodManager.SHOW_IMPLICIT);
                                }
                            }
                        }
                    }, 40L);
                } else {
                    mImeView.resetEditorBuffer();
                    if (imm != null) {
                        imm.hideSoftInputFromWindow(mImeView.getWindowToken(), 0);
                    }
                    mImeView.clearFocus();
                }
            }
        });
    }

    private static final class HitagiImeView extends View {
        private final Editable mEditable = Editable.Factory.getInstance().newEditable("");
        private String         mComposing = "";

        HitagiImeView(Context context) {
            super(context);
            setAlpha(0.0f);
            setFocusable(true);
            setFocusableInTouchMode(true);
            setClickable(false);
            setLongClickable(false);
            setLayoutParams(new ViewGroup.LayoutParams(1, 1));
        }

        void resetEditorBuffer() {
            mComposing = "";
            mEditable.clear();
        }

        void commitPendingAndReset() {
            if (!mComposing.isEmpty()) {
                emitImeEvent(IME_KIND_COMMIT, mComposing, mComposing.length(), 0);
            }
            mComposing = "";
            mEditable.clear();
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            return false;
        }

        @Override
        public boolean onCheckIsTextEditor() {
            return true;
        }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
            outAttrs.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES;
            outAttrs.imeOptions = EditorInfo.IME_ACTION_SEND
                    | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                    | EditorInfo.IME_FLAG_NO_FULLSCREEN;
            outAttrs.initialSelStart = mEditable.length();
            outAttrs.initialSelEnd   = mEditable.length();
            return new HitagiInputConnection(this);
        }

        private final class HitagiInputConnection extends BaseInputConnection {
            HitagiInputConnection(View targetView) {
                super(targetView, true);
            }

            @Override
            public Editable getEditable() {
                return mEditable;
            }

            @Override
            public boolean setComposingText(CharSequence text, int newCursorPosition) {
                final boolean ok = super.setComposingText(text, newCursorPosition);
                final String  s  = text != null ? text.toString() : "";
                mComposing       = s;
                if (s.isEmpty()) {
                    emitImeEvent(IME_KIND_END, null, 0, 0);
                } else {
                    final int caret = newCursorPosition > 0 ? s.length() : 0;
                    emitImeEvent(IME_KIND_UPDATE, s, caret, 0);
                }
                return ok;
            }

            @Override
            public boolean commitText(CharSequence text, int newCursorPosition) {
                final boolean ok = super.commitText(text, newCursorPosition);
                final String  s  = text != null ? text.toString() : "";
                mComposing       = "";
                emitImeEvent(IME_KIND_COMMIT, s, s.length(), 0);
                return ok;
            }

            @Override
            public boolean finishComposingText() {
                final boolean ok = super.finishComposingText();
                if (!mComposing.isEmpty()) {
                    final String pending = mComposing;
                    mComposing = "";
                    emitImeEvent(IME_KIND_COMMIT, pending, pending.length(), 0);
                } else {
                    emitImeEvent(IME_KIND_END, null, 0, 0);
                }
                return ok;
            }

            @Override
            public boolean deleteSurroundingText(int beforeLength, int afterLength) {
                final boolean ok = super.deleteSurroundingText(beforeLength, afterLength);
                if (!mComposing.isEmpty() && getComposingSpanStart(mEditable) < 0) {
                    mComposing = "";
                    emitImeEvent(IME_KIND_END, null, 0, 0);
                }
                for (int i = 0; i < beforeLength; ++i) {
                    emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_BACKSPACE);
                }
                for (int i = 0; i < afterLength; ++i) {
                    emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_DELETE);
                }
                return ok;
            }

            @Override
            public boolean deleteSurroundingTextInCodePoints(int beforeLength, int afterLength) {
                final boolean ok = super.deleteSurroundingTextInCodePoints(beforeLength, afterLength);
                if (!mComposing.isEmpty() && getComposingSpanStart(mEditable) < 0) {
                    mComposing = "";
                    emitImeEvent(IME_KIND_END, null, 0, 0);
                }
                for (int i = 0; i < beforeLength; ++i) {
                    emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_BACKSPACE);
                }
                for (int i = 0; i < afterLength; ++i) {
                    emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_DELETE);
                }
                return ok;
            }

            @Override
            public boolean sendKeyEvent(KeyEvent event) {
                if (event == null) {
                    return false;
                }
                if (event.getAction() == KeyEvent.ACTION_MULTIPLE) {
                    final String chars = event.getCharacters();
                    if (chars != null && !chars.isEmpty()) {
                        mComposing = "";
                        emitImeEvent(IME_KIND_COMMIT, chars, chars.length(), 0);
                        return true;
                    }
                }
                if (event.getAction() == KeyEvent.ACTION_DOWN) {
                    final int code = event.getKeyCode();
                    if (code == KeyEvent.KEYCODE_DEL) {
                        if (!mComposing.isEmpty()) {
                            mComposing = "";
                            emitImeEvent(IME_KIND_END, null, 0, 0);
                        }
                        emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_BACKSPACE);
                        return true;
                    }
                    if (code == KeyEvent.KEYCODE_FORWARD_DEL) {
                        emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_DELETE);
                        return true;
                    }
                    if (code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_NUMPAD_ENTER) {
                        if (!mComposing.isEmpty()) {
                            final String pending = mComposing;
                            mComposing = "";
                            emitImeEvent(IME_KIND_COMMIT, pending, pending.length(), 0);
                        }
                        emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_ENTER);
                        return true;
                    }
                    if (code == KeyEvent.KEYCODE_DPAD_LEFT) {
                        emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_LEFT);
                        return true;
                    }
                    if (code == KeyEvent.KEYCODE_DPAD_RIGHT) {
                        emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_RIGHT);
                        return true;
                    }
                    if (code == KeyEvent.KEYCODE_ESCAPE) {
                        emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_ESCAPE);
                        return true;
                    }
                    final int unicode = event.getUnicodeChar();
                    if (unicode >= 32) {
                        final String ch = new String(Character.toChars(unicode));
                        mComposing = "";
                        emitImeEvent(IME_KIND_COMMIT, ch, ch.length(), 0);
                        return true;
                    }
                }
                return super.sendKeyEvent(event);
            }

            @Override
            public boolean performEditorAction(int editorAction) {
                if (editorAction == EditorInfo.IME_ACTION_SEND
                        || editorAction == EditorInfo.IME_ACTION_DONE
                        || editorAction == EditorInfo.IME_ACTION_GO
                        || editorAction == EditorInfo.IME_ACTION_NEXT
                        || editorAction == EditorInfo.IME_ACTION_UNSPECIFIED) {
                    if (!mComposing.isEmpty()) {
                        final String pending = mComposing;
                        mComposing = "";
                        emitImeEvent(IME_KIND_COMMIT, pending, pending.length(), 0);
                    }
                    emitImeEvent(IME_KIND_KEY, null, 0, IME_KEY_ENTER);
                    return true;
                }
                return super.performEditorAction(editorAction);
            }
        }
    }
}
