package app.opentv.tv;

import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.SurfaceView;
import android.view.ViewGroup;
import android.widget.FrameLayout;

import androidx.annotation.OptIn;
import androidx.media3.common.C;
import androidx.media3.common.ColorInfo;
import androidx.media3.common.Format;
import androidx.media3.common.MediaItem;
import androidx.media3.common.MimeTypes;
import androidx.media3.common.PlaybackException;
import androidx.media3.common.Player;
import androidx.media3.common.TrackSelectionOverride;
import androidx.media3.common.Tracks;
import androidx.media3.common.VideoSize;
import androidx.media3.common.text.CueGroup;
import androidx.media3.common.util.UnstableApi;
import androidx.media3.datasource.BaseDataSource;
import androidx.media3.datasource.DataSource;
import androidx.media3.datasource.DataSpec;
import androidx.media3.datasource.DefaultDataSource;
import androidx.media3.datasource.DefaultHttpDataSource;
import androidx.media3.datasource.HttpDataSource;
import androidx.media3.exoplayer.DefaultLoadControl;
import androidx.media3.exoplayer.DefaultRenderersFactory;
import androidx.media3.exoplayer.ExoPlayer;
import androidx.media3.exoplayer.source.DefaultMediaSourceFactory;
import androidx.media3.exoplayer.source.MediaSource;
import androidx.media3.exoplayer.trackselection.DefaultTrackSelector;
import androidx.media3.exoplayer.upstream.DefaultLoadErrorHandlingPolicy;
import androidx.media3.extractor.DefaultExtractorsFactory;
import androidx.media3.ui.SubtitleView;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/* The video plane under the app (core/video.h on Android TV): Media3's ExoPlayer on a SurfaceView behind SDL's
   transparent drawing, as LG's video plane sits under the app there. The box's own decoders take the picture (Dolby
   Vision, HDR10/HDR10+, HLG where it has them; a Dolby Vision file with an HDR10 or SDR base plays on that base where
   the box has no Dolby Vision decoder); the sound is passed through to the TV or receiver (Dolby Digital (Plus), DTS,
   TrueHD) when the output takes it, and decoded in the app (FFmpeg) when it does not. Subtitles inside the file are
   drawn by Media3's subtitle view; the app draws every other subtitle itself. The native side reads poll() once a frame. */
@OptIn(markerClass = UnstableApi.class)
public final class VideoPlane {
    private static ExoPlayer player;
    private static DefaultTrackSelector selector;
    private static FrameLayout box;      /* clips the picture to its window (a crop shows part of a larger picture) */
    private static SurfaceView view;
    private static SubtitleView subs;
    private static android.view.View.OnLayoutChangeListener layoutListener;
    private static androidx.media3.exoplayer.analytics.AnalyticsListener analyticsListener;
    private static Player.Listener playerListener;
    private static final Handler ui = new Handler(Looper.getMainLooper());
    private static final Runnable tickRunnable = VideoPlane::tick;
    private static Runnable volFadeRunnable;
    private static Runnable modeMatchRunnable;
    private static Runnable modeRestoreRunnable;
    /* for the native side: 0 idle, 1 loading, 2 playing, 3 paused, 4 buffering, 5 ended, 6 error (VidState) */
    private static volatile long state, pos, dur, buf, vw, vh, firstFrame, hasMedia, seeking, fpsm, unsup, changed;
    private static volatile float par = 1.0f;
    private static volatile int aspectMode = 0; /* 0 = Auto (PAR), 1 = 16:9 Fill, 2 = Zoom */
    private static volatile String error = "", hdr = "";
    private static volatile String audioLines = "", textLines = "";
    private static volatile int audioCur = -1;
    private static float[] place = { 0, 0, 1, 1, 0, 0, 1, 1 };
    private static boolean wantPlay = true, live, builtLive;
    private static int volTarget = 100;
    private static volatile int dtsMode, builtDts = -1;   /* 0 auto, 1 convert, 2 off */
    private static volatile int liveBufMode = 1, builtLiveBuf = 1; /* 0 low, 1 balanced, 2 high */
    private static volatile Map<String, String> proxyHeaders = Collections.emptyMap();
    private static volatile List<MediaItem.SubtitleConfiguration> extSubs = Collections.emptyList();
    private static volatile String[] prefAudioLangs = new String[0];
    private static volatile String[] prefTextLangs = new String[0];
    private static volatile boolean prefTextOff = true;

    public static void setDts(int m) { dtsMode = m; run(() -> { if (player != null && builtDts != dtsMode) { release(); } }); }
    public static void setLiveBuffer(int m) { int c = m < 0 ? 0 : m > 2 ? 2 : m; liveBufMode = c; run(() -> { if (player != null && live && builtLiveBuf != liveBufMode) { release(); } }); }
    public static void setAspect(final int m) { aspectMode = m; run(VideoPlane::applyPlace); }

    private static String[] parseLangList(String raw) {
        if (raw == null) return new String[0];
        List<String> out = new ArrayList<>();
        for (String tok : raw.split(",")) {
            String t = tok.trim();
            if (!t.isEmpty() && !out.contains(t)) out.add(t);
        }
        return out.toArray(new String[0]);
    }

    private static void applyLangPrefs(DefaultTrackSelector.Parameters.Builder pb) {
        String[] aud = prefAudioLangs;
        if (aud != null && aud.length > 0) pb.setPreferredAudioLanguages(aud);
        else pb.setPreferredAudioLanguages();
        String[] txt = prefTextLangs;
        if (prefTextOff || txt == null || txt.length == 0) {
            pb.setPreferredTextLanguages();
            pb.setTrackTypeDisabled(C.TRACK_TYPE_TEXT, true);
        } else {
            pb.setPreferredTextLanguages(txt);
            pb.setTrackTypeDisabled(C.TRACK_TYPE_TEXT, false);
        }
    }

    public static void setProxyHeaders(final String headersBlock) {
        if (headersBlock == null || headersBlock.trim().isEmpty()) {
            proxyHeaders = Collections.emptyMap();
            return;
        }
        Map<String, String> parsed = new LinkedHashMap<>();
        for (String line : headersBlock.split("\\r?\\n")) {
            int colon = line.indexOf(':');
            if (colon <= 0) continue;
            String k = line.substring(0, colon).trim();
            String v = line.substring(colon + 1).trim();
            if (!k.isEmpty()) parsed.put(k, v);
        }
        proxyHeaders = parsed.isEmpty() ? Collections.emptyMap() : Collections.unmodifiableMap(parsed);
    }

    public static void setExternalSubs(final String subsTsv) {
        if (subsTsv == null || subsTsv.trim().isEmpty()) {
            extSubs = Collections.emptyList();
            return;
        }
        List<MediaItem.SubtitleConfiguration> out = new ArrayList<>();
        for (String line : subsTsv.split("\\r?\\n")) {
            if (line.trim().isEmpty()) continue;
            String[] parts = line.split("\t", -1);
            String u = "", lang = "", label = "";
            if (parts.length >= 4) {
                u = parts[1].trim();
                lang = parts[2].trim();
                label = parts[3].trim();
            } else if (parts.length >= 3) {
                u = parts[0].trim();
                lang = parts[1].trim();
                label = parts[2].trim();
            } else {
                continue;
            }
            String low = u.toLowerCase(Locale.ROOT);
            if (!(low.startsWith("http://") || low.startsWith("https://") || low.startsWith("file://") || low.startsWith("content://"))) {
                continue;
            }
            String pathOnly = low;
            int q = pathOnly.indexOf('?');
            if (q >= 0) pathOnly = pathOnly.substring(0, q);
            int h = pathOnly.indexOf('#');
            if (h >= 0) pathOnly = pathOnly.substring(0, h);
            String mime = pathOnly.endsWith(".vtt") ? MimeTypes.TEXT_VTT : MimeTypes.APPLICATION_SUBRIP;
            MediaItem.SubtitleConfiguration.Builder sb = new MediaItem.SubtitleConfiguration.Builder(Uri.parse(u))
                .setMimeType(mime)
                .setSelectionFlags(0);
            if (!lang.isEmpty()) sb.setLanguage(lang);
            if (!label.isEmpty()) sb.setLabel(label);
            else if (!lang.isEmpty()) sb.setLabel(lang);
            out.add(sb.build());
        }
        extSubs = out.isEmpty() ? Collections.emptyList() : Collections.unmodifiableList(out);
    }

    public static void setPreferredAudio(final String iso2) {
        prefAudioLangs = parseLangList(iso2);
        run(() -> {
            if (selector != null) {
                DefaultTrackSelector.Parameters.Builder pb = selector.buildUponParameters();
                if (prefAudioLangs.length > 0) pb.setPreferredAudioLanguages(prefAudioLangs);
                else pb.setPreferredAudioLanguages();
                selector.setParameters(pb.build());
            }
        });
    }

    public static void setPreferredText(final String iso2) {
        String trimmed = iso2 == null ? "" : iso2.trim().toLowerCase(Locale.ROOT);
        if (trimmed.isEmpty() || trimmed.equals("off") || trimmed.equals("none")) {
            prefTextOff = true;
            prefTextLangs = new String[0];
        } else {
            String[] parsed = parseLangList(iso2);
            prefTextLangs = parsed;
            prefTextOff = parsed.length == 0;
        }
        run(() -> {
            if (selector != null) {
                DefaultTrackSelector.Parameters.Builder pb = selector.buildUponParameters().clearOverridesOfType(C.TRACK_TYPE_TEXT);
                if (prefTextOff) {
                    pb.setPreferredTextLanguages();
                    pb.setTrackTypeDisabled(C.TRACK_TYPE_TEXT, true);
                } else {
                    pb.setPreferredTextLanguages(prefTextLangs);
                    pb.setTrackTypeDisabled(C.TRACK_TYPE_TEXT, false);
                }
                selector.setParameters(pb.build());
            }
        });
    }

    private static void run(Runnable r) { if (Looper.myLooper() == Looper.getMainLooper()) r.run(); else ui.post(r); }

    /* the viewer's colour and brightness (video_atv.c sends them): white and black until then */
    private static int subFg = android.graphics.Color.WHITE, subEdge = android.graphics.Color.BLACK, subBg = android.graphics.Color.TRANSPARENT;
    private static int subSizePct = 120;
    private static androidx.media3.ui.CaptionStyleCompat subStyleOf(int fg, int edge, int bg) {
        int safeEdge = android.graphics.Color.alpha(edge) == 0 ? android.graphics.Color.BLACK : edge;
        return new androidx.media3.ui.CaptionStyleCompat(fg, bg, android.graphics.Color.TRANSPARENT,
            androidx.media3.ui.CaptionStyleCompat.EDGE_TYPE_OUTLINE, safeEdge, null); }
    private static float subUp = 0.06f;   /* safe TV overscan bottom padding (the viewer's Position) */
    public static void subStyle(final int fg, final int edge, final int posPct) { run(() -> { subFg = fg; subEdge = edge; subUp = Math.max(0.05f, posPct / 100f);
        if (subs != null) { subs.setStyle(subStyleOf(fg, edge, subBg)); subs.setBottomPaddingFraction(osdOpen ? Math.max(subUp, 0.25f) : subUp); } }); }
    public static void subSize(final int pct) { run(() -> { subSizePct = pct < 50 ? 50 : pct > 200 ? 200 : pct;
        if (subs != null) subs.setFractionalTextSize(0.0533f * (subSizePct / 100f)); }); }
    public static void subBg(final int bg) { run(() -> { subBg = bg;
        if (subs != null) subs.setStyle(subStyleOf(subFg, subEdge, subBg)); }); }

    /* the lines Media3 reads itself. The view is hidden while it has none: a shown full-screen view that draws makes the
       window count as drawn everywhere, and Android then blends the whole window over the app's picture every frame
       (one full screen of composition for nothing: on a box drawing it in software, a large part of each frame).
       SubtitleView must stay in front of SDL's SurfaceView (bringToFront) or Android renders subtitles behind the
       overlay surface where they are invisible; when the seek bar is open, nudge bottom padding above it so
       subtitle lines remain visible and readable instead of being clipped off. */
    private static boolean osdOpen = false;
    private static void applySubClip() {
        if (subs == null) return;
        subs.setClipBounds(null);
        subs.setBottomPaddingFraction(osdOpen ? Math.max(subUp, 0.25f) : subUp);
    }
    public static void setOsdOpen(final boolean open) {
        if (osdOpen == open) return;
        osdOpen = open;
        run(VideoPlane::applySubClip);
    }
    private static void cues(java.util.List<androidx.media3.common.text.Cue> c) {
        if (subs == null) return; subs.setCues(c);
        int v = c == null || c.isEmpty() ? android.view.View.INVISIBLE : android.view.View.VISIBLE;
        if (subs.getVisibility() != v) subs.setVisibility(v);
        if (v == android.view.View.VISIBLE) { subs.bringToFront(); applySubClip(); } }

    private static void detachViews() {
        ViewGroup root = MainActivity.layout();
        if (root != null) {
            if (layoutListener != null) { root.removeOnLayoutChangeListener(layoutListener); }
            if (box != null) root.removeView(box);
            if (subs != null) root.removeView(subs);
        }
        layoutListener = null;
        box = null;
        view = null;
        subs = null;
    }

    private static void cancelUiCallbacks() {
        ui.removeCallbacks(tickRunnable);
        if (volFadeRunnable != null) { ui.removeCallbacks(volFadeRunnable); volFadeRunnable = null; }
        if (modeMatchRunnable != null) { ui.removeCallbacks(modeMatchRunnable); modeMatchRunnable = null; }
        if (modeRestoreRunnable != null) { ui.removeCallbacks(modeRestoreRunnable); modeRestoreRunnable = null; }
    }

    private static void destroyPlayer(boolean clearSessionState) {
        cancelUiCallbacks();
        if (player != null) {
            try {
                if (analyticsListener != null) player.removeAnalyticsListener(analyticsListener);
                if (playerListener != null) player.removeListener(playerListener);
                if (view != null) player.clearVideoSurfaceView(view);
                player.stop();
                player.clearMediaItems();
                player.release();
            } catch (Throwable ignored) { }
            player = null;
        }
        analyticsListener = null;
        playerListener = null;
        selector = null;
        audioGroups.clear();
        textGroups.clear();
        audioIdx.clear();
        textIdx.clear();
        detachViews();
        bufFrom = 0;
        if (clearSessionState) {
            lastUrl = null;
            keptParams = null;
            freed = false;
            freedPos = 0;
            loadAt = 0;
            hasMedia = 0;
            firstFrame = 0;
            seeking = 0;
            state = 0;
            pos = 0;
            dur = 0;
            buf = 0;
            vw = 0;
            vh = 0;
            fpsm = 0;
            unsup = 0;
            error = "";
            hdr = "";
            audioLines = "";
            textLines = "";
            audioCur = -1;
            osdOpen = false;
            proxyHeaders = Collections.emptyMap();
            extSubs = Collections.emptyList();
            changed = 1;
            ChunkedVodDataSource.clearRedirectCache();
        }
    }

    private static void ensure() {
        MainActivity a = MainActivity.self; if (a == null || player != null) return;
        ViewGroup root = MainActivity.layout(); if (root == null) return;
        detachViews();
        box = new FrameLayout(a); box.setClipChildren(true);
        view = new SurfaceView(a);
        box.addView(view, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.TOP | Gravity.LEFT));
        root.addView(box, 0, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));   /* under SDL's surface */
        subs = new SubtitleView(a);   /* must stay in front of SDL's SurfaceView so subtitles are visible */
        subs.setStyle(subStyleOf(subFg, subEdge, subBg));
        subs.setBackgroundColor(android.graphics.Color.TRANSPARENT);
        subs.setApplyEmbeddedStyles(false); subs.setApplyEmbeddedFontSizes(false); subs.setFractionalTextSize(0.0533f * (subSizePct / 100f)); subs.setBottomPaddingFraction(subUp);
        subs.setVisibility(android.view.View.INVISIBLE);   /* (shown only while it has lines: see cues()) */
        root.addView(subs, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        subs.bringToFront();
        layoutListener = (v, l, t, r, b, ol, ot, or, ob) -> { applyPlace(); applySubClip(); };
        root.addOnLayoutChangeListener(layoutListener);

        selector = new DefaultTrackSelector(a);
        if (keptParams != null) { selector.setParameters(keptParams); keptParams = null; } /* (the film's own track choices, kept over a release in the background) */
        DefaultTrackSelector.Parameters.Builder initPb = selector.buildUponParameters().setTunnelingEnabled(false)
            .setAllowInvalidateSelectionsOnRendererCapabilitiesChange(true);   /* a receiver switched on mid-film: passthrough taken again */
        applyLangPrefs(initPb);
        selector.setParameters(initPb.build());
        /* Settings › Audio › DTS sound: Auto = the box's decoders (or passthrough) first, FFmpeg after; Convert = FFmpeg first
           (always decoded in the app); Off = the box alone */
        DefaultRenderersFactory rf = new DefaultRenderersFactory(a)
            .setExtensionRendererMode(dtsMode == 1 ? DefaultRenderersFactory.EXTENSION_RENDERER_MODE_PREFER : dtsMode == 2 ? DefaultRenderersFactory.EXTENSION_RENDERER_MODE_OFF : DefaultRenderersFactory.EXTENSION_RENDERER_MODE_ON)
            .setEnableDecoderFallback(true);
        builtDts = dtsMode;
        /* the buffer from the box's memory: a 1 GB box keeps less ahead than a 4 GB one (the torrent engine has its own) */
        long memMb = 0, freeMb = -1; try { android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
            ((android.app.ActivityManager) a.getSystemService(android.content.Context.ACTIVITY_SERVICE)).getMemoryInfo(mi); memMb = mi.totalMem / (1024 * 1024);
            freeMb = (mi.availMem - mi.threshold) / (1024 * 1024); } catch (Throwable e) { }
        /* as much as the box can spare: a remux at 40-60 Mbit/s needs tens of MB to ride out a slow second (12 MB was two
           seconds of it). The size for the box's memory, then no more than what is free now, less the system's own low
           mark and room for the video decoder */
        int tierMb = memMb > 0 && memMb < 1300 ? 32 : memMb < 2600 ? 48 : memMb < 4600 ? 128 : 256;
        int reserveMb = 200;
        int bufMb = freeMb < 0 ? (memMb > 0 && memMb < 1300 ? 24 : memMb < 2600 ? 48 : 96) : (int) Math.max(24, Math.min(tierMb, freeMb - reserveMb));
        long heapMb = Runtime.getRuntime().maxMemory() / (1024 * 1024); int heapCap = heapMb > 0 ? (int) Math.max(24, heapMb / 2) : bufMb;
        if (bufMb > heapCap) bufMb = heapCap;
        int liveCapMb = liveBufMode == 0 ? 16 : liveBufMode == 2 ? 40 : 24;
        if (live) bufMb = Math.min(bufMb, liveCapMb);
        int bufBytes = bufMb * 1024 * 1024;
        MainActivity.log("[video] player buffer " + bufMb + " MB (live=" + live + ", mode=" + liveBufMode + ", " + memMb + " MB RAM, " + freeMb + " MB free, heap " + heapMb + " MB)");
        builtLive = live;
        builtLiveBuf = liveBufMode;
        int minBufMs = live ? (liveBufMode == 0 ? 1500 : liveBufMode == 2 ? 4000 : 2500) : 45000;
        int maxBufMs = live ? (liveBufMode == 0 ? 8000 : liveBufMode == 2 ? 25000 : 15000) : 120000;
        int playBufMs = live ? (liveBufMode == 0 ? 750 : liveBufMode == 2 ? 1500 : 1000) : 8000;
        int rebufMs = live ? (liveBufMode == 0 ? 1500 : liveBufMode == 2 ? 3500 : 2000) : 8000;
        DefaultLoadControl lc = new DefaultLoadControl.Builder()
            .setBufferDurationsMs(minBufMs, maxBufMs, playBufMs, rebufMs)
            .setBackBuffer(live ? 0 : 4000, false)
            .setTargetBufferBytes(bufBytes)
            .setPrioritizeTimeOverSizeThresholds(false)
            .build();
        DefaultHttpDataSource.Factory http = new DefaultHttpDataSource.Factory().setAllowCrossProtocolRedirects(true)
            .setUserAgent("VLC/3.0.20 LibVLC/3.0.20").setConnectTimeoutMs(20000).setReadTimeoutMs(30000);
        DataSource.Factory dsFactory = new DefaultDataSource.Factory(a, http);
        DefaultExtractorsFactory ex = new DefaultExtractorsFactory().setConstantBitrateSeekingEnabled(true);
        DefaultMediaSourceFactory msf = new DefaultMediaSourceFactory(dsFactory, new MkvSeekHead.Factory(ex))
            .setLoadErrorHandlingPolicy(new DefaultLoadErrorHandlingPolicy(6)); /* (Matroska: an index listed in a second SeekHead found too) */
        player = new ExoPlayer.Builder(a, rf).setTrackSelector(selector).setLoadControl(lc).setMediaSourceFactory(msf)
            .setVideoChangeFrameRateStrategy(C.VIDEO_CHANGE_FRAME_RATE_STRATEGY_ONLY_IF_SEAMLESS).build();
        player.setSeekParameters(live ? androidx.media3.exoplayer.SeekParameters.DEFAULT : androidx.media3.exoplayer.SeekParameters.CLOSEST_SYNC);
        if (rate != 1f) { applied = rate; player.setPlaybackParameters(new androidx.media3.common.PlaybackParameters(rate)); } /* (the speed kept over a new player: one let go on a small box in the background, or rebuilt for DTS) */
        /* what the logs need to tell a stutter's cause: the decoder (a box's own, or software), frames dropped (the decoder or
           the box too slow), and each wait for data once the picture runs (the source too slow) */
        analyticsListener = new androidx.media3.exoplayer.analytics.AnalyticsListener() {
            /* the player's own timeline, as webOS's "[video] ev" lines read (SHARE 40): buffering's start and end, the end */
            @Override public void onPlaybackStateChanged(EventTime t, int st) {
                long now = android.os.SystemClock.elapsedRealtime();
                ExoPlayer p = player;
                if (st == Player.STATE_BUFFERING) { if (bufFrom == 0) { bufFrom = now; MainActivity.log("[video] ev buffering at " + (t.currentPlaybackPositionMs / 100) / 10.0 + " s (" + (p != null ? p.getTotalBufferedDuration() : 0) + " ms ahead)"); } }
                else if (bufFrom != 0) { MainActivity.log("[video] ev buffering done after " + (now - bufFrom) + " ms"); bufFrom = 0; }
                if (st == Player.STATE_ENDED) MainActivity.log("[video] ev ended");
                if (st == androidx.media3.common.Player.STATE_BUFFERING && firstFrame == 1) MainActivity.log("[video] waiting for data at " + (t.currentPlaybackPositionMs / 100) / 10.0 + " s (" + (p != null ? p.getTotalBufferedDuration() : 0) + " ms buffered)");
            }
            @Override public void onVideoDecoderInitialized(EventTime t, String name, long initializedMs, long initMs) { MainActivity.log("[video] decoder " + name + " (ready in " + initMs + " ms)"); }
            @Override public void onDroppedVideoFrames(EventTime t, int dropped, long elapsedMs) { droppedFilm += dropped; MainActivity.log("[video] " + dropped + " frames dropped in " + elapsedMs + " ms (" + droppedFilm + " this film)"); }
        };
        player.addAnalyticsListener(analyticsListener);
        player.setVideoSurfaceView(view);
        /* a film takes the sound (another app's sound pauses it, a call or the assistant ducks it); headphones or a
           receiver going away pauses it */
        player.setAudioAttributes(new androidx.media3.common.AudioAttributes.Builder().setUsage(C.USAGE_MEDIA).setContentType(C.AUDIO_CONTENT_TYPE_MOVIE).build(), true);
        player.setHandleAudioBecomingNoisy(true);
        playerListener = new Player.Listener() {
            @Override public void onPlaybackStateChanged(int s) { readState(); }
            /* the speed the player really runs at: a speed asked for and not taken (sound passed through to the TV or a
               receiver, which cannot be sped up) is refused, and the app goes back to 1x */
            @Override public void onPlaybackParametersChanged(androidx.media3.common.PlaybackParameters p) {
                if (Math.abs(p.speed - applied) > 0.01f && applied != 1f && Math.abs(applied - rate) < 0.001f) { MainActivity.log("[video] speed " + applied + "x refused, playing at " + p.speed + "x"); rate = 1f; applied = 1f; rateRefused.set(true); } }
            @Override public void onIsPlayingChanged(boolean p) { readState(); }
            @Override public void onPlayerError(PlaybackException e) {
                MainActivity.log("[video] ev error " + e.getErrorCodeName() + " (" + e.errorCode + ")" + (e.getCause() != null ? ": " + e.getCause().getClass().getSimpleName() : ""));
                error = e.getErrorCodeName() + (e.getCause() != null ? ": " + e.getCause().getMessage() : ""); state = 6; changed = 1;
                MainActivity.log("[video] " + error); MainActivity.keepScreen(false); }
            @Override public void onRenderedFirstFrame() { if (firstFrame == 0 && loadAt != 0) MainActivity.log("[video] ev first picture after " + (android.os.SystemClock.elapsedRealtime() - loadAt) + " ms"); firstFrame = 1; }
            @Override public void onVideoSizeChanged(VideoSize s) { vw = s.width; vh = s.height; par = (s.pixelWidthHeightRatio > 0.01f) ? s.pixelWidthHeightRatio : 1.0f; applyPlace(); }
            @Override public void onTracksChanged(Tracks t) { readTracks(t); }
            @Override public void onCues(CueGroup g) { cues(g.cues); }
            @Override public void onPositionDiscontinuity(Player.PositionInfo o, Player.PositionInfo n, int reason) { if (reason == Player.DISCONTINUITY_REASON_SEEK) seeking = 1; }
        };
        player.addListener(playerListener);
        ui.removeCallbacks(tickRunnable);
        ui.post(tickRunnable);
    }
    /* the position and the buffer, read on the main thread (the player's thread) ten times a second */
    private static void tick() {
        ExoPlayer p = player; if (p == null || hasMedia == 0) return;
        pos = p.getCurrentPosition(); long d = p.getDuration(); dur = d == C.TIME_UNSET ? 0 : d; buf = p.getBufferedPosition();
        if (seeking == 1 && p.getPlaybackState() == Player.STATE_READY) {
            seeking = 0;
            if (seekAt != 0) {
                MainActivity.log("[video] ev seek_ready after " + (android.os.SystemClock.elapsedRealtime() - seekAt) + " ms (" + p.getTotalBufferedDuration() + " ms ahead)");
                seekAt = 0;
            }
        }
        readState(); ui.postDelayed(tickRunnable, 100);
    }
    private static void readState() {
        ExoPlayer p = player; if (p == null) return;
        if (state == 6) return;
        int s = p.getPlaybackState();
        long st = s == Player.STATE_IDLE ? (hasMedia == 1 ? 1 : 0) : s == Player.STATE_BUFFERING ? (firstFrame == 1 ? 4 : 1) : s == Player.STATE_ENDED ? 5 : p.getPlayWhenReady() ? 2 : 3;
        if (st == 5) MainActivity.keepScreen(false);
        state = st;
    }

    /* ---- tracks: one line per track, "index \t lang \t name \t codec \t channels \t forced" ---- */
    private static final List<Tracks.Group> audioGroups = new ArrayList<>(), textGroups = new ArrayList<>();
    private static final List<Integer> audioIdx = new ArrayList<>(), textIdx = new ArrayList<>();
    private static void readTracks(Tracks t) {
        audioGroups.clear(); textGroups.clear(); audioIdx.clear(); textIdx.clear();
        StringBuilder al = new StringBuilder(), tl = new StringBuilder(); int na = 0, nt = 0, cur = -1; boolean selUnsup = false; String vh0 = hdr;
        for (Tracks.Group g : t.getGroups()) {
            for (int i = 0; i < g.length; i++) {
                Format f = g.getTrackFormat(i);
                if (g.getType() == C.TRACK_TYPE_AUDIO) {
                    audioGroups.add(g); audioIdx.add(i);
                    al.append(na).append('\t').append(nz(f.language)).append('\t').append(audioName(f)).append('\t').append(codec(f)).append('\t').append(f.channelCount > 0 ? f.channelCount : 0).append('\t').append(g.isTrackSupported(i) ? 1 : 0).append('\n');   /* (last: this box plays it, decoded or passed through) */
                    if (g.isTrackSelected(i)) { cur = na; if (!g.isTrackSupported(i)) selUnsup = true; }
                    na++;
                } else if (g.getType() == C.TRACK_TYPE_TEXT) {
                    String m = nz(f.sampleMimeType);   /* broadcast captions carried in the picture (CEA-608/708, live channels' machine captions): never offered, as on the LG TV */
                    if (m.contains("cea-608") || m.contains("cea-708")) continue;
                    textGroups.add(g); textIdx.add(i);
                    tl.append(nt).append('\t').append(nz(f.language)).append('\t').append(nz(f.label)).append('\t').append(nz(f.sampleMimeType)).append('\t').append(0).append('\t').append((f.selectionFlags & C.SELECTION_FLAG_FORCED) != 0 ? 1 : 0).append('\n');
                    nt++;
                } else if (g.getType() == C.TRACK_TYPE_VIDEO && g.isTrackSelected(i)) {
                    hdr = hdrOf(f); fpsm = f.frameRate > 0 ? (long) (f.frameRate * 1000) : 0;
                    matchMode(f.frameRate, f.height);
                }
            }
        }
        audioLines = al.toString(); textLines = tl.toString(); audioCur = cur; unsup = selUnsup ? 1 : 0;
        if (!hdr.equals(vh0) || true) changed = 1;
    }
    private static String nz(String s) { return s == null ? "" : s.replace('\t', ' ').replace('\n', ' '); }
    /* the sound's codec as the app's rules name it ("dts", "truehd", "eac3", "ac3", "aac"...) */
    /* an audio track's name as the LG TV gives it, the line under its language in the tray: "EAC3 5.1 Atmos" */
    private static String audioName(Format f) {
        String c = codec(f).toUpperCase(java.util.Locale.ROOT); int ch = f.channelCount;
        boolean atmos = MimeTypes.AUDIO_E_AC3_JOC.equals(f.sampleMimeType) || (MimeTypes.AUDIO_TRUEHD.equals(f.sampleMimeType) && f.label != null && f.label.toLowerCase(java.util.Locale.ROOT).contains("atmos"));
        return nz(c + (ch == 6 ? " 5.1" : ch == 8 ? " 7.1" : ch == 2 ? " 2.0" : ch == 1 ? " 1.0" : "") + (atmos ? " Atmos" : ""));
    }
    private static String codec(Format f) {
        String m = f.sampleMimeType == null ? "" : f.sampleMimeType;
        switch (m) {
            case MimeTypes.AUDIO_DTS: case MimeTypes.AUDIO_DTS_EXPRESS: return "dts";
            case MimeTypes.AUDIO_DTS_HD: return "dts-hd";
            case MimeTypes.AUDIO_DTS_X: return "dts-x";
            case MimeTypes.AUDIO_TRUEHD: return "truehd";
            case MimeTypes.AUDIO_E_AC3: case MimeTypes.AUDIO_E_AC3_JOC: return "eac3";
            case MimeTypes.AUDIO_AC3: return "ac3";
            case MimeTypes.AUDIO_AC4: return "ac4";
            case MimeTypes.AUDIO_AAC: return "aac";
            case MimeTypes.AUDIO_OPUS: return "opus";
            case MimeTypes.AUDIO_FLAC: return "flac";
            case MimeTypes.AUDIO_MPEG: return "mp3";
            default: return m.startsWith("audio/") ? m.substring(6) : m;
        }
    }
    /* the picture's HDR, as the LG app's player names it */
    private static String hdrOf(Format f) {
        String m = f.sampleMimeType == null ? "" : f.sampleMimeType, c = f.codecs == null ? "" : f.codecs;
        if (MimeTypes.VIDEO_DOLBY_VISION.equals(m) || c.startsWith("dvh") || c.startsWith("dva") || c.startsWith("dav1")) return "DolbyVision";
        ColorInfo ci = f.colorInfo;
        if (ci != null) { if (ci.colorTransfer == C.COLOR_TRANSFER_ST2084) return "HDR10"; if (ci.colorTransfer == C.COLOR_TRANSFER_HLG) return "HLG"; }
        return "none";
    }

    /* ---- calls from the native side (any thread) ---- */
    /* the playback speed (0.5-2, 1 normal), kept over loads until set again (video.h video_set_rate) */
    private static volatile float rate = 1f; private static float applied = 1f; /* applied: what was last handed to the player (its thread) */
    private static final java.util.concurrent.atomic.AtomicBoolean rateRefused = new java.util.concurrent.atomic.AtomicBoolean();
    public static void setRate(float r) { final float v = r < 0.25f || r > 4f ? 1f : r; rate = v; run(() -> { applied = v; if (player != null) player.setPlaybackParameters(new androidx.media3.common.PlaybackParameters(v)); }); }
    public static boolean takeRateRefused() { return rateRefused.getAndSet(false); }
    /* what the next load is (video_atv.c, before each load): a film the player opened (1), or the home screen's trailer (0) */
    private static volatile boolean film;
    public static void setFilm(int on) { film = on != 0; }
    private static long loadAt, bufFrom, seekAt; /* (the timeline: when the load was asked, when buffering/seek began) */
    private static MediaSource buildMediaSource(MainActivity a, MediaItem item, boolean isLive, Map<String, String> hdrs) {
        Map<String, String> reqHdrs = new LinkedHashMap<>();
        reqHdrs.put("Connection", "keep-alive");
        reqHdrs.put("Accept-Encoding", "identity");
        if (hdrs != null && !hdrs.isEmpty()) reqHdrs.putAll(hdrs);
        DefaultHttpDataSource.Factory http = new DefaultHttpDataSource.Factory()
            .setAllowCrossProtocolRedirects(true)
            .setUserAgent("VLC/3.0.20 LibVLC/3.0.20")
            .setConnectTimeoutMs(20000)
            .setReadTimeoutMs(30000)
            .setDefaultRequestProperties(reqHdrs);
        DataSource.Factory dsFactory = isLive
            ? new DefaultDataSource.Factory(a, http)
            : new DefaultDataSource.Factory(a, () -> new PrefetchDataSource(new RedirectCacheDataSource(http.createDataSource())));
        DefaultExtractorsFactory ex = new DefaultExtractorsFactory().setConstantBitrateSeekingEnabled(true);
        DefaultLoadErrorHandlingPolicy errPol = new DefaultLoadErrorHandlingPolicy(6);
        String u = item.localConfiguration != null && item.localConfiguration.uri != null
            ? item.localConfiguration.uri.toString().toLowerCase(Locale.ROOT) : "";
        boolean isAdaptive = u.contains(".m3u8") || u.contains(".mpd") || u.contains("/hls") || u.contains("/dash");
        boolean isMp4 = u.contains(".mp4") || u.contains(".m4v") || u.contains(".mov");
        androidx.media3.extractor.ExtractorsFactory ef = isMp4 ? ex : new MkvSeekHead.Factory(ex);
        if (!isLive && !isAdaptive) {
            return new androidx.media3.exoplayer.source.ProgressiveMediaSource.Factory(dsFactory, ef)
                .setContinueLoadingCheckIntervalBytes(2 * 1024 * 1024)
                .setLoadErrorHandlingPolicy(errPol)
                .createMediaSource(item);
        }
        return new DefaultMediaSourceFactory(dsFactory, ef)
            .setLoadErrorHandlingPolicy(errPol)
            .createMediaSource(item);
    }

    public static void load(final String url, final long startMs, final boolean isLive) {
        lastUrl = url; freed = false; loadAt = android.os.SystemClock.elapsedRealtime(); bufFrom = 0;
        MainActivity.log("[video] ev load (" + (isLive ? "live" : film ? "film" : "trailer") + (startMs > 0 ? ", from " + startMs / 1000 + " s" : "") + ")"); /* (never the address: it can carry a token) */
        droppedFilm = 0; state = 1; firstFrame = 0; hasMedia = 1; error = ""; hdr = ""; vw = vh = 0; pos = startMs; dur = 0; buf = 0; unsup = 0; seeking = 0; changed = 1;
        audioLines = ""; textLines = ""; audioCur = -1; wantPlay = true; live = isLive;
        final Map<String, String> streamHeaders = proxyHeaders;
        final List<MediaItem.SubtitleConfiguration> streamSubs = extSubs;
        MainActivity.keepScreen(true);
        run(() -> {
            if (player != null && builtLive != isLive) {
                destroyPlayer(false);
            }
            ensure(); if (player == null) { state = 6; error = "no player"; return; }
            DefaultTrackSelector.Parameters.Builder pb = selector.buildUponParameters().clearOverridesOfType(C.TRACK_TYPE_TEXT);
            applyLangPrefs(pb);
            /* a film's stream with several sizes (HLS, DASH): its largest the decoder plays, not only up to the screen's
               present mode (Media3's default: a box running its menus at 1080p never took a 4K track; the TV's mode then
               follows the film, matchMode). The trailer stays within the screen's mode */
            MainActivity a = MainActivity.self;
            if (film) pb.clearViewportSizeConstraints(); else if (a != null) pb.setViewportSizeToPhysicalDisplaySize(a, true);
            selector.setParameters(pb.build());
            MediaItem.Builder b = new MediaItem.Builder().setUri(Uri.parse(url));
            if (isLive) b.setLiveConfiguration(new MediaItem.LiveConfiguration.Builder().build());
            if (streamSubs != null && !streamSubs.isEmpty()) b.setSubtitleConfigurations(streamSubs);
            player.setVolume(volTarget / 100f);
            MediaSource ms = buildMediaSource(a, b.build(), isLive, streamHeaders);
            if (startMs > 0) player.setMediaSource(ms, startMs); else player.setMediaSource(ms);
            player.setPlayWhenReady(true); player.prepare();
            cues(java.util.Collections.emptyList());
            ui.removeCallbacks(tickRunnable);
            ui.post(tickRunnable);
        });
    }
    public static void unload() {
        state = 0; hasMedia = 0; firstFrame = 0; changed = 1; MainActivity.keepScreen(false); restoreMode();
        run(() -> {
            ui.removeCallbacks(tickRunnable);
            if (volFadeRunnable != null) { ui.removeCallbacks(volFadeRunnable); volFadeRunnable = null; }
            audioGroups.clear(); textGroups.clear(); audioIdx.clear(); textIdx.clear();
            audioLines = ""; textLines = ""; audioCur = -1;
            if (player != null) { player.stop(); player.clearMediaItems(); }
            cues(java.util.Collections.emptyList());
        });
    }
    public static void play() { wantPlay = true; run(() -> { if (player != null) { if (player.getPlaybackState() == Player.STATE_ENDED) player.seekTo(0); player.play(); } }); }
    public static void pause() { wantPlay = false; run(() -> { if (player != null) player.pause(); }); }
    public static void seek(final long ms) { seeking = 1; seekAt = android.os.SystemClock.elapsedRealtime(); pos = ms; MainActivity.log("[video] ev seek to " + ms + " ms"); run(() -> { if (player != null) player.seekTo(ms); }); }
    /* the volume, reached over easeMs (the trailer's sound fading in and out) */
    public static void volume(final int pct, final int easeMs) {
        volTarget = Math.max(0, Math.min(100, pct));
        run(() -> {
            if (volFadeRunnable != null) { ui.removeCallbacks(volFadeRunnable); volFadeRunnable = null; }
            if (player == null) return;
            final float from = player.getVolume(), to = volTarget / 100f;
            final long t0 = android.os.SystemClock.uptimeMillis();
            if (easeMs <= 0) { player.setVolume(to); return; }
            volFadeRunnable = new Runnable() { public void run() {
                if (player == null) { volFadeRunnable = null; return; }
                float k = Math.min(1f, (android.os.SystemClock.uptimeMillis() - t0) / (float) easeMs);
                player.setVolume(from + (to - from) * k);
                if (k < 1f) ui.postDelayed(this, 16); else volFadeRunnable = null;
            } };
            ui.post(volFadeRunnable);
        });
    }
    public static String tracks(int type) { return type == 1 ? audioLines : textLines; }
    public static int current(int type) { return type == 1 ? audioCur : -1; }
    public static void select(final int type, final int idx) {
        run(() -> {
            if (player == null || selector == null) return;
            int tt = type == 1 ? C.TRACK_TYPE_AUDIO : C.TRACK_TYPE_TEXT;
            List<Tracks.Group> gs = type == 1 ? audioGroups : textGroups; List<Integer> is = type == 1 ? audioIdx : textIdx;
            DefaultTrackSelector.Parameters.Builder p = selector.buildUponParameters().clearOverridesOfType(tt);
            if (idx < 0 || idx >= gs.size()) { if (tt == C.TRACK_TYPE_TEXT) p.setTrackTypeDisabled(tt, true); }
            else { p.setTrackTypeDisabled(tt, false); p.setOverrideForType(new TrackSelectionOverride(gs.get(idx).getMediaTrackGroup(), is.get(idx))); }
            selector.setParameters(p.build());
            /* Switching audio tracks on MKV/AC3/DTS/TrueHD can leave the A/V clock out of sync (choppy video)
               until a seek resets the renderers. Perform an in-place re-sync seek on VOD streams. */
            if (tt == C.TRACK_TYPE_AUDIO && !live && hasMedia == 1) {
                long at = Math.max(0, player.getCurrentPosition());
                seeking = 1;
                pos = at;
                player.seekTo(at);
                MainActivity.log("[video] audio track switched, re-synced at " + at + " ms");
            }
        });
    }
    /* the picture's place: part (sx, sy, sw, sh) of the decoded frame shown in the rectangle (x, y, w, h), all as
       fractions (of the frame, of the screen); the whole frame in a rectangle is (0, 0, 1, 1, ...) */
    public static void place(float sx, float sy, float sw, float sh, float x, float y, float w, float h) {
        final float[] p = { sx, sy, sw, sh, x, y, w, h }; run(() -> { place = p; applyPlace(); });
    }
    private static void applyPlace() {
        ViewGroup root = MainActivity.layout(); if (box == null || view == null || root == null) return;
        int W = root.getWidth(), H = root.getHeight(); if (W <= 0 || H <= 0) return;
        float[] p = place;
        int bx = Math.round(p[4] * W), by = Math.round(p[5] * H), bw = Math.max(1, Math.round(p[6] * W)), bh = Math.max(1, Math.round(p[7] * H));
        /* the whole frame fitted inside the box (its shape kept); a crop: the frame scaled so its part fills the box */
        int fw, fh, fx, fy;
        if (p[2] >= 0.999f && p[3] >= 0.999f && p[0] <= 0.001f && p[1] <= 0.001f) {
            float ar = vw > 0 && vh > 0 ? ((float) vw * par) / vh : 16f / 9f;
            if (aspectMode == 1) {
                fw = bw; fh = bh; fx = 0; fy = 0;
            } else if (aspectMode == 2) {
                if ((float) bw / bh > ar) { fw = bw; fh = Math.round(bw / ar); } else { fh = bh; fw = Math.round(bh * ar); }
                fx = (bw - fw) / 2; fy = (bh - fh) / 2;
            } else {
                if ((float) bw / bh > ar) { fh = bh; fw = Math.round(bh * ar); } else { fw = bw; fh = Math.round(bw / ar); }
                fx = (bw - fw) / 2; fy = (bh - fh) / 2;
            }
        } else {
            fw = Math.round(bw / p[2]); fh = Math.round(bh / p[3]); fx = -Math.round(p[0] * fw); fy = -Math.round(p[1] * fh);
        }
        ViewGroup.LayoutParams bl = box.getLayoutParams();
        FrameLayout.LayoutParams vl = (FrameLayout.LayoutParams) view.getLayoutParams();
        boolean boxChanged = (bl.width != bw || bl.height != bh || box.getX() != bx || box.getY() != by);
        boolean vidChanged = (vl.width != fw || vl.height != fh || vl.leftMargin != fx || vl.topMargin != fy);
        if (!boxChanged && !vidChanged) return;
        MainActivity.log("[video] place box " + bx + "," + by + " " + bw + "x" + bh + " frame " + fx + "," + fy + " " + fw + "x" + fh + " (root " + W + "x" + H + ", video " + vw + "x" + vh + ")");
        if (boxChanged) {
            box.setX(bx); box.setY(by);
            if (bl.width != bw || bl.height != bh) { bl.width = bw; bl.height = bh; box.setLayoutParams(bl); }
        }
        if (vidChanged) {
            vl.width = fw; vl.height = fh; vl.leftMargin = fx; vl.topMargin = fy;
            view.setLayoutParams(vl);
        }
    }

    /* poll: state, position ms, duration ms, buffered ms, width, height, first frame shown, has media, seeking, fps x1000, sound unsupported, changed */
    public static long[] poll() {
        long c = changed; changed = 0;
        return new long[] { state, pos, dur, buf, vw, vh, firstFrame, hasMedia, seeking, fpsm, unsup, c };
    }
    public static String text(int what) { return what == 0 ? error : hdr; }

    /* ---- the TV's mode follows the film: a 4K film on a box in 1080p goes to the screen's 4K mode (its refresh rate the
       film's or a whole multiple of it when the screen has one, else the rate the box runs at now, else the closest), so
       it is shown in 4K, also when the file does not say its frame rate; a film whose rate the screen's mode does not fit
       goes to a mode of the same size that fits (23.976 at 23.976 / 47.95, 25 at 50, ...). Nothing when the screen
       already fits it or has no such mode. The mode the app found is restored when the film ends. Android 6 and up ---- */
    private static long droppedFilm; /* (frames dropped since this film was loaded: the log) */
    private static int savedMode = -1;
    private static void matchMode(final float fps, final int height) {
        if (android.os.Build.VERSION.SDK_INT < 23 || !film) return; /* (the home screen's trailer never changes the TV's mode) */
        if (modeMatchRunnable != null) { ui.removeCallbacks(modeMatchRunnable); modeMatchRunnable = null; }
        modeMatchRunnable = () -> {
            modeMatchRunnable = null;
            MainActivity a = MainActivity.self; if (a == null || a.isFinishing() || a.isDestroyed()) return;
            android.view.Display d = a.getWindowManager().getDefaultDisplay(); android.view.Display.Mode cur = d.getMode(), best = null;
            int curH = Math.min(cur.getPhysicalWidth(), cur.getPhysicalHeight()), want = Math.max(curH, height > 1080 ? 2160 : 0);
            boolean known = fps > 1, up = want > curH, locked = false; float curHz = cur.getRefreshRate();
            /* the TV's own "match content frame rate" setting (Android 12 and up): "never" leaves the rate alone (a 4K film
               still goes to the 4K mode, at the box's own rate); "seamless only" changes the rate only where the screen does
               it without going blank (the present mode's alternative rates) */
            float[] seamless = null;
            if (android.os.Build.VERSION.SDK_INT >= 31) try { android.hardware.display.DisplayManager dm = (android.hardware.display.DisplayManager) a.getSystemService(android.content.Context.DISPLAY_SERVICE);
                int pref = dm != null ? dm.getMatchContentFrameRateUserPreference() : android.hardware.display.DisplayManager.MATCH_CONTENT_FRAMERATE_UNKNOWN;
                if (pref == android.hardware.display.DisplayManager.MATCH_CONTENT_FRAMERATE_NEVER) { known = false; locked = true; }
                else if (pref == android.hardware.display.DisplayManager.MATCH_CONTENT_FRAMERATE_SEAMLESSS_ONLY) seamless = cur.getAlternativeRefreshRates(); } catch (Throwable t) { }
            if (!up && (!known || fits(curHz, fps))) return;
            /* a film file (not live, not HLS or DASH: those streams are often 50 or 60 fps when they do not say) */
            String u = lastUrl != null ? lastUrl.toLowerCase(java.util.Locale.ROOT) : "";
            boolean fileFilm = !live && !u.contains(".m3u8") && !u.contains(".mpd") && !u.contains("/hls") && !u.contains("/dash");
            int bestScore = -1;
            for (android.view.Display.Mode m : d.getSupportedModes()) {
                int h = Math.min(m.getPhysicalWidth(), m.getPhysicalHeight()); float hz = m.getRefreshRate();
                if (h != want) continue;
                boolean fit = known && fits(hz, fps);
                if (!up && !fit) continue;   /* (the same size: only for a rate that fits) */
                if (!up && seamless != null && !inRates(seamless, hz)) continue;   /* ("seamless only": a rate the screen changes to without a blank) */
                /* fitting the film first (its lowest multiple); a 4K film whose rate the file does not say: a cinema rate (nearly
                   every such film is 23.976 or 24, and the TV's 4K at 24 needs less of the HDMI link than at 60), unless the TV's
                   setting keeps the rate; then the box's own rate, then the closest to it */
                boolean cinema = up && !known && !locked && fileFilm && hz < 30.5f && (fits(hz, 23.976f) || fits(hz, 24f)); /* (23.976 or 24 Hz itself, never a multiple: a TV with 4K at 60 and 120 kept 60) */
                int score = fit ? 3000 - Math.round(hz) : cinema ? 2500 - Math.round(hz) : Math.abs(hz - curHz) < 0.5f ? 2000 : 1000 - Math.round(Math.abs(hz - curHz) * 10);
                if (score > bestScore) { bestScore = score; best = m; }
            }
            if (best == null || best.getModeId() == cur.getModeId()) return;
            if (savedMode < 0) savedMode = cur.getModeId();
            android.view.WindowManager.LayoutParams lp = a.getWindow().getAttributes(); lp.preferredDisplayModeId = best.getModeId(); a.getWindow().setAttributes(lp);
            MainActivity.log("[video] screen mode " + best.getPhysicalWidth() + "x" + best.getPhysicalHeight() + " @ " + best.getRefreshRate() + " Hz for a " + height + "p film at " + (known ? fps + " fps" : "an unknown frame rate") + " (was " + curH + "p @ " + curHz + " Hz)");
        };
        ui.post(modeMatchRunnable);
    }
    private static boolean inRates(float[] rates, float hz) { for (float r : rates) if (Math.abs(r - hz) < 0.01f) return true; return false; }
    private static boolean fits(float hz, float fps) { float k = hz / fps; return Math.abs(k - Math.round(k)) < 0.01f && Math.round(k) >= 1; }
    private static void restoreMode() {
        if (savedMode < 0) return; final int id = savedMode; savedMode = -1;
        if (modeRestoreRunnable != null) { ui.removeCallbacks(modeRestoreRunnable); modeRestoreRunnable = null; }
        modeRestoreRunnable = () -> {
            modeRestoreRunnable = null;
            MainActivity a = MainActivity.self; if (a == null || a.isFinishing() || a.isDestroyed()) return;
            android.view.WindowManager.LayoutParams lp = a.getWindow().getAttributes(); lp.preferredDisplayModeId = id; a.getWindow().setAttributes(lp);
        };
        ui.post(modeRestoreRunnable);
    }

    /* the activity leaves (Home, another app): the film pauses where it is */
    /* a box with little memory: the player let go while the app is not seen (its decoder and buffers are what Android
       kills the app for in the background; Google's TV memory rule), the film brought back at the same place, paused, with
       its tracks, when the app is seen again. What the app reads (state, place) stays as it was meanwhile */
    private static String lastUrl; private static boolean freed; private static long freedPos; private static DefaultTrackSelector.Parameters keptParams;
    private static boolean smallBox() { try { android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo(); MainActivity a = MainActivity.self;
            ((android.app.ActivityManager) a.getSystemService(android.content.Context.ACTIVITY_SERVICE)).getMemoryInfo(mi); return mi.totalMem > 0 && mi.totalMem < 2300L * 1024 * 1024; } catch (Throwable t) { return false; } }
    static void onStop() { run(() -> {
        if (player == null || hasMedia != 1 || lastUrl == null || !smallBox()) return;
        freedPos = Math.max(0, player.getCurrentPosition()); keptParams = selector != null ? selector.getParameters() : null; freed = true;
        MainActivity.log("[video] the app is not seen: the player let go (a small box), the film kept at " + freedPos / 1000 + " s");
        destroyPlayer(false); }); }
    static void onStart() { run(() -> {
        if (!freed || lastUrl == null) return; freed = false; final String u = lastUrl; final long at = freedPos; final boolean lv = live;
        MainActivity.log("[video] the app is seen again: the film loaded back at " + at / 1000 + " s, paused");
        ensure(); if (player == null) return;
        MediaItem.Builder b = new MediaItem.Builder().setUri(Uri.parse(u)); if (lv) b.setLiveConfiguration(new MediaItem.LiveConfiguration.Builder().build());
        if (extSubs != null && !extSubs.isEmpty()) b.setSubtitleConfigurations(extSubs);
        player.setVolume(volTarget / 100f);
        MediaSource ms = buildMediaSource(MainActivity.self, b.build(), lv, proxyHeaders);
        if (at > 0 && !lv) player.setMediaSource(ms, at); else player.setMediaSource(ms);
        wantPlay = false; player.setPlayWhenReady(false); player.prepare(); cues(java.util.Collections.emptyList());
        ui.removeCallbacks(tickRunnable); ui.post(tickRunnable); }); }
    static void onPause() { run(() -> { if (player != null && player.isPlaying()) { player.pause(); } }); }
    static void release() { run(() -> { destroyPlayer(true); MainActivity.keepScreen(false); }); }

    /* Reads progressive VOD streams in 4 MB HTTP Range chunks so IPTV proxies/CDNs never throttle or stall
       a single long-lived open socket after 30-45 minutes. Transparently falls back to single stream if Range unsupported. */
    /* Dedicated background read-ahead ring buffer (4 MB, 64 KB bursts) for VOD, matching VLC's
       continuous HTTP socket draining so the TCP window never collapses between extractor reads. */
    private static final class PrefetchDataSource extends BaseDataSource {
        private static final int RING_BYTES = 4 * 1024 * 1024;
        private static final int READ_CHUNK = 64 * 1024;

        private final DataSource upstream;
        private final byte[] ring = new byte[RING_BYTES];
        private final Object lock = new Object();
        private int head = 0, tail = 0, count = 0;
        private volatile boolean closed = false;
        private boolean eof = false;
        private IOException ioErr = null;
        private Thread reader;
        private boolean started = false;
        private Uri uri;
        private long openedAtMs = 0, bytesTotal = 0, lastLogMs = 0;

        PrefetchDataSource(DataSource upstream) {
            super(true);
            this.upstream = upstream;
        }

        @Override public long open(DataSpec dataSpec) throws IOException {
            uri = dataSpec.uri;
            started = false;
            closed = false;
            eof = false;
            ioErr = null;
            head = tail = count = 0;
            openedAtMs = android.os.SystemClock.elapsedRealtime();
            lastLogMs = openedAtMs;
            bytesTotal = 0;
            transferInitializing(dataSpec);
            long res = upstream.open(dataSpec);
            Uri u = upstream.getUri();
            if (u != null) uri = u;
            started = true;
            transferStarted(dataSpec);
            reader = new Thread(this::pump, "otv-prefetch");
            reader.setDaemon(true);
            reader.start();
            return res;
        }

        private void pump() {
            byte[] tmp = new byte[READ_CHUNK];
            try {
                while (!closed) {
                    int space;
                    synchronized (lock) {
                        while (!closed && count >= RING_BYTES) {
                            try { lock.wait(50); } catch (InterruptedException ignored) { }
                        }
                        if (closed) return;
                        space = Math.min(READ_CHUNK, RING_BYTES - count);
                    }
                    int r = upstream.read(tmp, 0, space);
                    if (r == C.RESULT_END_OF_INPUT) {
                        synchronized (lock) { eof = true; lock.notifyAll(); }
                        return;
                    }
                    if (r > 0) {
                        synchronized (lock) {
                            int first = Math.min(r, RING_BYTES - tail);
                            System.arraycopy(tmp, 0, ring, tail, first);
                            if (r > first) System.arraycopy(tmp, first, ring, 0, r - first);
                            tail = (tail + r) % RING_BYTES;
                            count += r;
                            bytesTotal += r;
                            lock.notifyAll();
                        }
                        long now = android.os.SystemClock.elapsedRealtime();
                        if (now - lastLogMs >= 5000) {
                            long dt = Math.max(1L, now - openedAtMs);
                            MainActivity.log("[video] ev net_rate " + (bytesTotal / dt) + " KB/s (" + (bytesTotal / (1024 * 1024)) + " MB)");
                            lastLogMs = now;
                        }
                    }
                }
            } catch (IOException e) {
                synchronized (lock) {
                    if (!closed) ioErr = e;
                    eof = true;
                    lock.notifyAll();
                }
            }
        }

        @Override public int read(byte[] buffer, int offset, int length) throws IOException {
            if (length == 0) return 0;
            synchronized (lock) {
                while (count == 0 && !eof && ioErr == null && !closed) {
                    try { lock.wait(50); } catch (InterruptedException ignored) { }
                }
                if (count == 0) {
                    if (ioErr != null) throw ioErr;
                    return C.RESULT_END_OF_INPUT;
                }
                int n = Math.min(length, count);
                int first = Math.min(n, RING_BYTES - head);
                System.arraycopy(ring, head, buffer, offset, first);
                if (n > first) System.arraycopy(ring, 0, buffer, offset + first, n - first);
                head = (head + n) % RING_BYTES;
                count -= n;
                lock.notifyAll();
                bytesTransferred(n);
                return n;
            }
        }

        @Override public Uri getUri() { return uri; }
        @Override public Map<String, List<String>> getResponseHeaders() { return upstream.getResponseHeaders(); }

        @Override public void close() {
            closed = true;
            synchronized (lock) { lock.notifyAll(); }
            Thread t = reader;
            reader = null;
            if (t != null) {
                t.interrupt();
            }
            try { upstream.close(); } catch (IOException ignored) { }
            if (t != null && t != Thread.currentThread()) {
                try { t.join(250); } catch (InterruptedException ignored) { }
            }
            uri = null;
            if (started) {
                started = false;
                transferEnded();
            }
        }
    }

    /* Lightweight 302-redirect caching wrapper WITHOUT forced 16MB byte-range chunking.
       On out-of-buffer seeks, opens the resolved edge server directly (saving a redirect/auth round-trip)
       and falls back transparently to the original URL if the cached redirect expires (403/404/410). */
    private static final class RedirectCacheDataSource extends BaseDataSource {
        private final HttpDataSource upstream;
        private boolean started;
        private Uri origUri;

        RedirectCacheDataSource(HttpDataSource upstream) {
            super(true);
            this.upstream = upstream;
        }

        @Override public long open(DataSpec dataSpec) throws IOException {
            origUri = dataSpec.uri;
            started = false;
            transferInitializing(dataSpec);
            Uri cached = ChunkedVodDataSource.cachedRedirect(origUri);
            DataSpec target = (cached != null) ? dataSpec.buildUpon().setUri(cached).build() : dataSpec;
            try {
                long res = upstream.open(target);
                Uri finalUri = upstream.getUri();
                if (finalUri != null && origUri != null && !finalUri.equals(origUri)) {
                    ChunkedVodDataSource.saveRedirect(origUri, finalUri);
                }
                started = true;
                transferStarted(dataSpec);
                return res;
            } catch (HttpDataSource.InvalidResponseCodeException e) {
                if (cached != null && (e.responseCode == 403 || e.responseCode == 404 || e.responseCode == 410)) {
                    ChunkedVodDataSource.dropRedirect(origUri);
                    try { upstream.close(); } catch (IOException ignored) { }
                    long res = upstream.open(dataSpec);
                    Uri finalUri = upstream.getUri();
                    if (finalUri != null && origUri != null && !finalUri.equals(origUri)) {
                        ChunkedVodDataSource.saveRedirect(origUri, finalUri);
                    }
                    started = true;
                    transferStarted(dataSpec);
                    return res;
                }
                throw e;
            }
        }

        @Override public int read(byte[] buffer, int offset, int length) throws IOException {
            int r = upstream.read(buffer, offset, length);
            if (r > 0) bytesTransferred(r);
            return r;
        }

        @Override public Uri getUri() {
            Uri u = upstream.getUri();
            return u != null ? u : origUri;
        }

        @Override public Map<String, List<String>> getResponseHeaders() {
            return upstream.getResponseHeaders();
        }

        @Override public void close() {
            origUri = null;
            try { upstream.close(); } catch (IOException ignored) { }
            if (started) {
                started = false;
                transferEnded();
            }
        }
    }

    private static final class ChunkedVodDataSource extends BaseDataSource {
        private static final long CHUNK_BYTES = 16L * 1024L * 1024L;
        private static final long REDIRECT_TTL_MS = 120_000L;
        private static final Map<String, CachedRedirect> REDIRECT_CACHE = new java.util.LinkedHashMap<String, CachedRedirect>(16, 0.75f, true) {
            @Override protected boolean removeEldestEntry(Map.Entry<String, CachedRedirect> e) { return size() > 16; }
        };
        private static final class CachedRedirect {
            final Uri uri;
            final long savedAtMs;
            CachedRedirect(Uri uri, long savedAtMs) { this.uri = uri; this.savedAtMs = savedAtMs; }
        }
        private static Uri cachedRedirect(Uri orig) {
            if (orig == null) return null;
            String k = orig.toString();
            synchronized (REDIRECT_CACHE) {
                CachedRedirect cr = REDIRECT_CACHE.get(k);
                if (cr == null) return null;
                if (android.os.SystemClock.elapsedRealtime() - cr.savedAtMs > REDIRECT_TTL_MS) {
                    REDIRECT_CACHE.remove(k);
                    return null;
                }
                return cr.uri;
            }
        }
        private static void saveRedirect(Uri orig, Uri fin) {
            if (orig == null || fin == null || orig.equals(fin)) return;
            synchronized (REDIRECT_CACHE) {
                REDIRECT_CACHE.put(orig.toString(), new CachedRedirect(fin, android.os.SystemClock.elapsedRealtime()));
            }
        }
        private static void dropRedirect(Uri orig) {
            if (orig == null) return;
            synchronized (REDIRECT_CACHE) { REDIRECT_CACHE.remove(orig.toString()); }
        }
        static void clearRedirectCache() {
            synchronized (REDIRECT_CACHE) { REDIRECT_CACHE.clear(); }
        }
        private final HttpDataSource upstream;
        private DataSpec origSpec;
        private Uri resolvedUri;
        private boolean chunking;
        private boolean upstreamOpened;
        private boolean started;
        private long curPos;
        private long totalSize = C.LENGTH_UNSET;
        private long chunkRemaining;

        ChunkedVodDataSource(HttpDataSource upstream) {
            super(true);
            this.upstream = upstream;
        }

        @Override public long open(DataSpec dataSpec) throws IOException {
            origSpec = dataSpec;
            started = false;
            transferInitializing(dataSpec);
            String u = dataSpec.uri != null ? dataSpec.uri.toString().toLowerCase(java.util.Locale.ROOT) : "";
            boolean isManifest = u.contains(".m3u8") || u.contains(".mpd") || u.contains("/hls") || u.contains("/dash");
            if (isManifest || dataSpec.length != C.LENGTH_UNSET) {
                chunking = false;
                long res = upstream.open(dataSpec);
                upstreamOpened = true;
                started = true;
                transferStarted(dataSpec);
                return res;
            }
            chunking = true;
            resolvedUri = cachedRedirect(dataSpec.uri);
            curPos = dataSpec.position;
            totalSize = C.LENGTH_UNSET;
            long firstLen = openChunk();
            if (firstLen == 0 && totalSize != C.LENGTH_UNSET && curPos >= totalSize) {
                return 0;
            }
            started = true;
            transferStarted(dataSpec);
            return (totalSize != C.LENGTH_UNSET) ? Math.max(0L, totalSize - origSpec.position) : C.LENGTH_UNSET;
        }

        private long openChunk() throws IOException {
            closeUpstream();
            long reqLen = CHUNK_BYTES;
            if (totalSize != C.LENGTH_UNSET) {
                long left = totalSize - curPos;
                if (left <= 0) { chunkRemaining = 0; return 0; }
                if (left < reqLen) reqLen = left;
            }
            Uri targetUri = (resolvedUri != null) ? resolvedUri : origSpec.uri;
            DataSpec chunkSpec = origSpec.buildUpon().setUri(targetUri).setPosition(curPos).setLength(reqLen).build();
            try {
                long got = upstream.open(chunkSpec);
                upstreamOpened = true;
                Uri finalUri = upstream.getUri();
                if (finalUri != null) { resolvedUri = finalUri; saveRedirect(origSpec.uri, finalUri); }
                Map<String, List<String>> hdrs = upstream.getResponseHeaders();
                long parsedTotal = parseContentRangeTotal(hdrs);
                if (parsedTotal > 0) {
                    totalSize = parsedTotal;
                    chunkRemaining = got;
                } else {
                    /* Server returned 200 OK without Content-Range (Range unsupported): fall back seamlessly */
                    chunking = false;
                    chunkRemaining = got;
                    if (got != C.LENGTH_UNSET && totalSize == C.LENGTH_UNSET) {
                        totalSize = curPos + got;
                    }
                }
                return got;
            } catch (HttpDataSource.InvalidResponseCodeException e) {
                if (e.responseCode == 416) {
                    if (totalSize == C.LENGTH_UNSET) totalSize = curPos;
                    chunkRemaining = 0;
                    return 0;
                }
                if (resolvedUri != null && (e.responseCode == 403 || e.responseCode == 404 || e.responseCode == 410)) {
                    dropRedirect(origSpec.uri); resolvedUri = null;
                    DataSpec retrySpec = origSpec.buildUpon().setPosition(curPos).setLength(reqLen).build();
                    long got = upstream.open(retrySpec);
                    upstreamOpened = true;
                    Uri finalUri = upstream.getUri();
                    if (finalUri != null) resolvedUri = finalUri;
                    Map<String, List<String>> hdrs = upstream.getResponseHeaders();
                    long parsedTotal = parseContentRangeTotal(hdrs);
                    if (parsedTotal > 0) { totalSize = parsedTotal; chunkRemaining = got; }
                    else { chunking = false; chunkRemaining = got; }
                    return got;
                }
                throw e;
            }
        }

        private static long parseContentRangeTotal(Map<String, List<String>> hdrs) {
            if (hdrs == null) return C.LENGTH_UNSET;
            for (Map.Entry<String, List<String>> e : hdrs.entrySet()) {
                if (e.getKey() != null && e.getKey().equalsIgnoreCase("Content-Range") && e.getValue() != null) {
                    for (String val : e.getValue()) {
                        int sl = val.lastIndexOf('/');
                        if (sl >= 0 && sl + 1 < val.length()) {
                            String tot = val.substring(sl + 1).trim();
                            if (!tot.equals("*")) {
                                try { return Long.parseLong(tot); } catch (NumberFormatException ignored) { }
                            }
                        }
                    }
                }
            }
            return C.LENGTH_UNSET;
        }

        @Override public int read(byte[] buffer, int offset, int length) throws IOException {
            if (length == 0) return 0;
            if (!chunking) {
                int r = upstream.read(buffer, offset, length);
                if (r > 0) bytesTransferred(r);
                return r;
            }
            for (int retry = 0; retry < 3; retry++) {
                if (totalSize != C.LENGTH_UNSET && curPos >= totalSize) {
                    return C.RESULT_END_OF_INPUT;
                }
                if (!upstreamOpened || chunkRemaining == 0) {
                    long opened = openChunk();
                    if (opened == 0 && totalSize != C.LENGTH_UNSET && curPos >= totalSize) {
                        return C.RESULT_END_OF_INPUT;
                    }
                }
                try {
                    int r = upstream.read(buffer, offset, length);
                    if (r == C.RESULT_END_OF_INPUT) {
                        closeUpstream();
                        chunkRemaining = 0;
                        if (totalSize != C.LENGTH_UNSET && curPos >= totalSize) {
                            return C.RESULT_END_OF_INPUT;
                        }
                        continue;
                    }
                    if (r > 0) {
                        curPos += r;
                        if (chunkRemaining > 0) chunkRemaining = Math.max(0L, chunkRemaining - r);
                        bytesTransferred(r);
                    }
                    return r;
                } catch (IOException e) {
                    closeUpstream();
                    chunkRemaining = 0;
                    if (retry == 1) { if (origSpec != null) dropRedirect(origSpec.uri); resolvedUri = null; }
                    if (retry == 2) throw e;
                    MainActivity.log("[video] chunk stall at " + (curPos / (1024 * 1024)) + " MB, reconnecting (" + (retry + 1) + ")");
                }
            }
            return C.RESULT_END_OF_INPUT;
        }

        @Override public Uri getUri() {
            Uri u = upstream.getUri();
            return u != null ? u : (origSpec != null ? origSpec.uri : null);
        }

        @Override public Map<String, List<String>> getResponseHeaders() {
            return upstream.getResponseHeaders();
        }

        private void closeUpstream() {
            if (upstreamOpened) {
                upstreamOpened = false;
                try { upstream.close(); } catch (IOException ignored) { }
            }
        }

        @Override public void close() {
            origSpec = null;
            resolvedUri = null;
            closeUpstream();
            if (started) {
                started = false;
                transferEnded();
            }
        }
    }
}

