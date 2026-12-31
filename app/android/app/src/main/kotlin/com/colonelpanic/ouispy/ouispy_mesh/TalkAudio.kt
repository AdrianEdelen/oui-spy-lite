package com.colonelpanic.ouispy.ouispy_mesh

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.AudioTrack
import android.media.MediaRecorder
import android.os.Handler
import android.os.Looper
import android.os.Process
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.EventChannel
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

/**
 * TALK's speaker and microphone on the phone (lib/data/talk_audio.dart), mono 16-bit at the rate
 * the app asks (16 kHz; 8 kHz when it says none), with no audio package in the app. Channel
 * ouispy/talk:
 *  - playStart {rate}: an AudioTrack (media, speech), streaming, fed by a thread of its own, which
 *    tops it up with silence whenever nothing waits: it never runs dry between frames, so a frame
 *    plays the moment it comes (a streaming track that runs dry stops, and one starting waits until
 *    its buffer has filled)
 *  - play {pcm}: samples queued for that thread (the call comes on the main thread: it returns at
 *    once); answers the ms still queued
 *  - playStop: the track stopped, what was queued dropped
 *  - micStart {rate} / micStop: an AudioRecord (voice communication: the phone's own echo
 *    canceller and levelling where it has them) read on a thread of its own 20 ms at a time, each
 *    piece to ouispy/talk/mic on the main thread
 * The microphone permission is asked for through ouispy/perm (MainActivity, "mic"). Kept with the
 * process, not the screen: the engine outlives MainActivity (it says why), and a screen made
 * again finds the speaker as it was.
 */
class TalkAudio private constructor(private val ctx: Context) : MethodChannel.MethodCallHandler, EventChannel.StreamHandler {
    private val main = Handler(Looper.getMainLooper())
    private var sink: EventChannel.EventSink? = null

    // the speaker
    @Volatile private var playRate = DEFAULT_RATE
    private var track: AudioTrack? = null
    private var writer: Thread? = null
    @Volatile private var playing = false
    private val queue = LinkedBlockingQueue<ByteArray>()
    private val queued = AtomicInteger(0) // bytes waiting in the queue
    @Volatile private var written = 0L // frames written to the track
    private var lowWater = 0 // frames: under this the track is topped up with silence

    // the microphone
    @Volatile private var micRate = DEFAULT_RATE
    private var rec: AudioRecord? = null
    private var reader: Thread? = null
    @Volatile private var recording = false

    override fun onMethodCall(call: MethodCall, result: MethodChannel.Result) {
        when (call.method) {
            "playStart" -> result.success(playStart(call.argument<Int>("rate") ?: DEFAULT_RATE))
            "play" -> result.success(play(call.argument<ByteArray>("pcm")))
            "playStop" -> {
                playStop()
                result.success(null)
            }
            "micStart" -> result.success(micStart(call.argument<Int>("rate") ?: DEFAULT_RATE))
            "micStop" -> {
                micStop()
                result.success(null)
            }
            else -> result.notImplemented()
        }
    }

    override fun onListen(arguments: Any?, events: EventChannel.EventSink?) {
        sink = events
    }

    override fun onCancel(arguments: Any?) {
        sink = null
    }

    // ------------------------------------------------------------ the speaker

    private fun playStart(rate: Int): Boolean {
        if (track != null && rate == playRate) return true
        if (track != null) playStop() // (another rate: made again)
        playRate = rate
        val min = AudioTrack.getMinBufferSize(playRate, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT)
        if (min <= 0) return false
        val t = try {
            AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                        .build()
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setSampleRate(playRate)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .build()
                )
                .setTransferMode(AudioTrack.MODE_STREAM)
                .setBufferSizeInBytes(min) // the smallest it plays from without a gap: the delay it adds
                .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                .build()
        } catch (e: Exception) {
            return false
        }
        if (t.state != AudioTrack.STATE_INITIALIZED) {
            t.release()
            return false
        }
        // topped up with silence under half its buffer, 20 to 30 ms: enough that it never runs dry,
        // and under what the app keeps queued while voice comes (30 ms and more: talk.dart), so
        // the silence fills only real gaps and adds no delay to an over
        lowWater = (t.bufferSizeInFrames / 2).coerceIn(playRate * 20 / 1000, playRate * 30 / 1000)
        try {
            t.play()
        } catch (e: Exception) {
            t.release()
            return false
        }
        track = t
        written = 0
        queue.clear()
        queued.set(0)
        playing = true
        writer = Thread({ feed(t) }, "talk-play").also { it.start() }
        return true
    }

    private fun feed(t: AudioTrack) {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO)
        val silence = ByteArray(playRate * 10 / 1000 * 2) // 10 ms
        write(t, ByteArray(t.bufferSizeInFrames * 2)) // filled once: a streaming track starts full
        while (playing) {
            val b = try {
                queue.poll(4, TimeUnit.MILLISECONDS)
            } catch (e: InterruptedException) {
                null
            }
            if (b != null) {
                queued.addAndGet(-b.size)
                write(t, b)
            } else if (ahead(t) < lowWater) {
                write(t, silence)
            }
        }
    }

    private fun write(t: AudioTrack, b: ByteArray) {
        var o = 0
        while (o < b.size && playing) {
            val n = t.write(b, o, b.size - o, AudioTrack.WRITE_BLOCKING)
            if (n <= 0) break
            o += n
        }
        written += o / 2
    }

    /** Frames written and not played yet. */
    private fun ahead(t: AudioTrack): Long = written - (t.playbackHeadPosition.toLong() and 0xFFFFFFFFL)

    private fun play(pcm: ByteArray?): Int {
        if (pcm == null || pcm.isEmpty() || track == null) return queuedMs()
        // never more than a second behind: the oldest goes
        while (queued.get() > playRate * 2) {
            val old = queue.poll() ?: break
            queued.addAndGet(-old.size)
        }
        queue.offer(pcm)
        queued.addAndGet(pcm.size)
        return queuedMs()
    }

    private fun queuedMs(): Int {
        val t = track ?: return 0
        val frames = queued.get() / 2 + maxOf(0L, ahead(t))
        return (frames * 1000 / playRate).toInt()
    }

    private fun playStop() {
        val t = track ?: return
        playing = false
        track = null
        queue.clear()
        queued.set(0)
        try {
            t.pause()
            t.flush() // a write blocked on a full buffer goes through, and its thread ends
        } catch (_: Exception) {
        }
        try {
            writer?.join(300)
        } catch (_: InterruptedException) {
        }
        writer = null
        try {
            t.stop()
        } catch (_: Exception) {
        }
        t.release()
    }

    // ------------------------------------------------------------ the microphone

    @SuppressLint("MissingPermission") // asked for first (MainActivity, "mic") and checked here
    private fun micStart(rate: Int): Boolean {
        if (rec != null && rate == micRate) return true
        if (rec != null) micStop() // (another rate: made again)
        if (ctx.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) return false
        micRate = rate
        val min = AudioRecord.getMinBufferSize(micRate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
        if (min <= 0) return false
        val fmt = AudioFormat.Builder()
            .setSampleRate(micRate)
            .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .build()
        var r: AudioRecord? = null
        // voice communication first (the phone's echo canceller and levelling), the plain
        // microphone where a phone does not have it
        for (src in intArrayOf(MediaRecorder.AudioSource.VOICE_COMMUNICATION, MediaRecorder.AudioSource.MIC)) {
            val a = try {
                AudioRecord.Builder().setAudioSource(src).setAudioFormat(fmt).setBufferSizeInBytes(maxOf(min, micRate * 2 / 5)).build()
            } catch (e: Exception) {
                null
            }
            if (a != null && a.state == AudioRecord.STATE_INITIALIZED) {
                r = a
                break
            }
            a?.release()
        }
        val got = r ?: return false
        try {
            got.startRecording()
        } catch (e: Exception) {
            got.release()
            return false
        }
        if (got.recordingState != AudioRecord.RECORDSTATE_RECORDING) { // another app holds the microphone
            got.release()
            return false
        }
        rec = got
        recording = true
        reader = Thread({ read(got) }, "talk-mic").also { it.start() }
        return true
    }

    private fun read(r: AudioRecord) {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO)
        val n = micRate * 20 / 1000 * 2 // 20 ms
        while (recording) {
            val b = ByteArray(n)
            var o = 0
            while (o < n && recording) {
                val k = r.read(b, o, n - o)
                if (k <= 0) break
                o += k
            }
            if (o == 0) {
                if (recording) Thread.sleep(10) // an error: not a busy loop
                continue
            }
            val out = if (o == n) b else b.copyOf(o)
            main.post { sink?.success(out) }
        }
    }

    private fun micStop() {
        val r = rec ?: return
        recording = false
        rec = null
        try {
            r.stop() // a read waiting returns
        } catch (_: Exception) {
        }
        try {
            reader?.join(300)
        } catch (_: InterruptedException) {
        }
        reader = null
        r.release()
    }

    companion object {
        private const val DEFAULT_RATE = 8000 // an app from before it said its rate

        // the application's context, kept with the process as the engine is
        @SuppressLint("StaticFieldLeak")
        private var one: TalkAudio? = null

        /** The channels on [messenger] (the one engine's); the audio itself kept with the process. */
        fun attach(ctx: Context, messenger: BinaryMessenger) {
            val t = one ?: TalkAudio(ctx.applicationContext).also { one = it }
            MethodChannel(messenger, "ouispy/talk").setMethodCallHandler(t)
            EventChannel(messenger, "ouispy/talk/mic").setStreamHandler(t)
        }
    }
}
