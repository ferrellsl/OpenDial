package io.github.derek20la.hidefradio

import android.content.Context
import android.graphics.BitmapFactory
import android.util.Log
import java.io.File
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicReference

/**
 * Cover art online (off by default, Settings): for stations that send only their logo (or ads)
 * where the song's cover should be, the cover is looked up by artist + title (CoverArtText ->
 * CoverArtLookup) and kept in a folder (CoverArtCache).
 *
 * [picture] never waits: it answers from memory or the folder, and when the song was never
 * looked up it starts ONE lookup on its own thread and answers null for now. When the lookup
 * finds something, [version] goes up and the screen and the notification ask again. A failed
 * lookup just means no picture; it never touches the audio or the screen.
 */
object CoverArt {

    private const val TAG = "CoverArt"
    private const val DIR = "cover_art"

    /** Goes up when a lookup found a picture or the cache was cleared. */
    @Volatile var version = 0
        private set

    private val worker = Executors.newSingleThreadExecutor { r ->
        Thread(r, "cover-art").apply { isDaemon = true; priority = Thread.MIN_PRIORITY }
    }

    // The song the worker should look up next; a newer song replaces one still waiting.
    private val next = AtomicReference<CoverArtText.Query?>(null)

    // The last answer, so the screen asking every second doesn't read the folder every time.
    @Volatile private var lastKey = ""
    @Volatile private var lastPicture: ByteArray? = null

    // Songs asked for in this run (looked up or being looked up): one lookup per song.
    private val asked = object : LinkedHashMap<String, Boolean>(64, 0.75f, true) {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<String, Boolean>?) = size > 500
    }

    @Volatile private var cache: CoverArtCache? = null
    @Volatile private var trimmed = false

    private fun cache(context: Context): CoverArtCache =
        cache ?: synchronized(this) {
            cache ?: CoverArtCache(File(context.applicationContext.cacheDir, DIR)).also { cache = it }
        }

    private fun maxBytes(context: Context) = Settings.coverArtCacheMb(context) * CoverArtCache.MB
    private fun maxAgeMs(context: Context) = Settings.coverArtMaxDays(context) * CoverArtCache.DAY_MS

    /**
     * The online cover for [artist] / [title], or null (setting off, not a song, not found,
     * or still being looked up). Safe to call often, from any thread.
     */
    fun picture(context: Context, artist: String, title: String): ByteArray? {
        if (!Settings.coverArtOnline(context)) return null
        val q = CoverArtText.clean(artist, title) ?: return null
        val key = q.key
        if (key == lastKey) return lastPicture
        val app = context.applicationContext
        val hit = cache(app).get(key, maxAgeMs(app))
        if (hit != null || synchronized(asked) { asked.containsKey(key) }) {
            lastKey = key
            lastPicture = (hit as? CoverArtCache.Hit.Picture)?.bytes?.takeIf { decodes(it) }
            return lastPicture
        }
        synchronized(asked) { asked[key] = true }
        lastKey = key
        lastPicture = null
        if (next.getAndSet(q) == null) worker.execute { work(app) }
        return null
    }

    private fun work(context: Context) {
        while (true) {
            val q = next.getAndSet(null) ?: return
            try {
                if (!trimmed) { trimmed = true; cache(context).trim(maxBytes(context), maxAgeMs(context)) }
                val started = System.currentTimeMillis()
                val lookup = CoverArtLookup(userAgent(context))
                val found = lookup.find(q)?.takeIf { decodes(it.picture) }
                val ms = System.currentTimeMillis() - started
                if (!Settings.coverArtOnline(context)) return            // switched off meanwhile
                if (found == null && lookup.failed) {
                    // No network or a server trouble: remember nothing, ask again next time.
                    synchronized(asked) { asked.remove(q.key) }
                    Log.i(TAG, "${q.artist} / ${q.title}: lookup failed ($ms ms)")
                    continue
                }
                cache(context).put(q.key, found?.picture)
                if (found != null) {
                    Log.i(TAG, "${q.artist} / ${q.title}: ${found.source}, ${found.picture.size / 1024} KB, $ms ms")
                    cache(context).trim(maxBytes(context), maxAgeMs(context))
                    if (lastKey == q.key) lastPicture = found.picture
                    version++
                } else {
                    Log.i(TAG, "${q.artist} / ${q.title}: not found ($ms ms)")
                }
            } catch (e: Throwable) {
                Log.w(TAG, "lookup failed: ${e.message}")
            }
        }
    }

    /** Is it a picture Android can show? (only reads its size) */
    private fun decodes(bytes: ByteArray): Boolean {
        val o = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, o)
        return o.outWidth > 0 && o.outHeight > 0
    }

    /** MusicBrainz wants the app's name, version and a way to reach its makers. */
    private fun userAgent(context: Context): String {
        val v = try {
            context.packageManager.getPackageInfo(context.packageName, 0).versionName
        } catch (e: Exception) { null } ?: "?"
        return "OpenDial/$v ( https://github.com/ferrellsl/OpenDial )"
    }

    /** "12.3 MB, 41 pictures" for Settings. */
    fun usage(context: Context): Pair<Long, Int> {
        val c = cache(context.applicationContext)
        return c.sizeBytes() to c.count()
    }

    /** Settings changed the limits: trim now (off the main thread). */
    fun trimSoon(context: Context) {
        val app = context.applicationContext
        worker.execute { try { cache(app).trim(maxBytes(app), maxAgeMs(app)) } catch (e: Throwable) {} }
    }

    fun clear(context: Context) {
        cache(context.applicationContext).clear()
        synchronized(asked) { asked.clear() }
        lastKey = ""
        lastPicture = null
        version++
    }
}
