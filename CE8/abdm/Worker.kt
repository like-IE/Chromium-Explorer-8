package ce8

import ir.amirab.downloader.*
import ir.amirab.downloader.connection.OkHttpHttpDownloaderClient
import ir.amirab.downloader.connection.UserAgentProvider
import ir.amirab.downloader.connection.proxy.*
import ir.amirab.downloader.db.MemoryDownloadListDB
import ir.amirab.downloader.db.MemoryDownloadPartStatesDB
import ir.amirab.downloader.downloaditem.DownloadJobStatus
import ir.amirab.downloader.downloaditem.http.*
import ir.amirab.downloader.utils.EmptyFileCreator
import ir.amirab.downloader.utils.IDiskStat
import kotlinx.coroutines.delay
import kotlinx.coroutines.job
import kotlinx.coroutines.runBlocking
import okhttp3.Call
import okhttp3.EventListener
import okhttp3.OkHttpClient
import okhttp3.HttpUrl.Companion.toHttpUrl
import java.io.File
import java.io.IOException
import java.io.OutputStream
import java.io.PrintStream
import java.net.ProxySelector
import java.nio.ByteBuffer
import java.nio.file.FileSystemException
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS
import java.nio.file.Path
import java.nio.file.attribute.UserDefinedFileAttributeView
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread
import kotlin.system.exitProcess

// One process and private pair of pipes per transfer. Neither command line
// arguments nor an HTTP listener expose links, credentials or local filenames.
private val output = System.out
private val commands = LinkedBlockingQueue<String>(16)
private val cancelled = AtomicBoolean(false)

// ABDM hands the response stream to a separate range writer. At that
// point OkHttp's dispatcher can already consider the async call finished.
// Track until the body closes so EOF can also unblock a socket read.
private object Requests : EventListener() {
    private val active = ConcurrentHashMap.newKeySet<Call>()

    override fun callStart(call: Call) {
        active.add(call)
        // A retry or the second probe may start while cancellation is in flight.
        if (cancelled.get()) call.cancel()
    }

    override fun callEnd(call: Call) { active.remove(call) }
    override fun callFailed(call: Call, ioe: IOException) { active.remove(call) }

    fun cancel() {
        cancelled.set(true)
        active.forEach { it.cancel() }
    }
}

private fun emit(message: String) {
    output.println(message)
    output.flush()
    if (output.checkError()) Requests.cancel()
}

private fun downloader(): HttpDownloader {
    val client = OkHttpClient.Builder()
        .eventListener(Requests)
        // The browser already resolved the final URL. Do not follow a second
        // redirect chain to an undisclosed origin or a login page.
        .followRedirects(false).followSslRedirects(false).build()
    return HttpDownloader(lazy {
        OkHttpHttpDownloaderClient(
            client,
            object : UserAgentProvider {
                override fun getUserAgent() = "ChromiumExplorer/8 ABDM/1.12.0"
            },
            object : ProxyStrategyProvider {
                override fun getProxyStrategyFor(url: String) = ProxyStrategy.UseSystem
            },
            object : SystemProxySelectorProvider {
                override fun getSystemProxySelector() = ProxySelector.getDefault()
            },
            AutoConfigurableProxyProvider.NoOp()
        )
    })
}

private fun markInternet(file: Path) {
    val view = requireNotNull(Files.getFileAttributeView(
        file, UserDefinedFileAttributeView::class.java, NOFOLLOW_LINKS))
    val zone = "[ZoneTransfer]\r\nZoneId=3\r\n".toByteArray()
    check(view.write("Zone.Identifier", ByteBuffer.wrap(zone)) == zone.size)
    check(view.size("Zone.Identifier") == zone.size)
}

private suspend fun transfer(url: String, dest: Path, expected: Long, etag: String, temp: Path): String {
    if (cancelled.get()) return "CANCELLED"
    val engine = downloader()
    val settings = DownloadSettings(defaultThreadCount = 8, maxDownloadRetryCount = 2)
    val db = MemoryDownloadListDB()
    val disk = object : IDiskStat {
        override fun getRemainingSpace(path: File) = temp.toFile().usableSpace
    }
    val manager = DownloadManager(db, MemoryDownloadPartStatesDB(), settings,
        EmptyFileCreator(disk) { settings.useSparseFileAllocation },
        DownloaderRegistry().apply { add(engine) }, temp.toFile())
    val headers = mutableMapOf("Accept-Encoding" to "identity")
    if (etag.isNotBlank()) {
        require(etag.matches(Regex("\"[!#-~]*\"")))
        headers["If-Match"] = etag
    }
    val file = temp.resolve("payload.part")
    val item = HttpDownloadItem(link = url, headers = headers, id = 1,
        folder = temp.toString(), name = file.fileName.toString(), preferredConnectionCount = 8)
    item.validateItem()
    manager.boot()
    db.add(item)
    val job = engine.createJob(item, manager)
    job.boot()
    val finished = try {
        awaitTransfer(job)
    } finally {
        // Shut down retry and status callbacks before inspecting the final
        // set of parts. Range writers have separate scopes and OS threads.
        job.close()
        job.scope.coroutineContext.job.join()
        job.stopAllParts()
        val destination = job.getDestination()
        job.getParts().forEach { destination.onPartCancelled(it) }
        destination.cleanUpJunkFiles()
    }
    if (cancelled.get()) return "CANCELLED"
    if (!finished) return "ERROR TRANSFER"
    check(Files.isRegularFile(file, NOFOLLOW_LINKS))
    val size = Files.size(file)
    check((expected <= 0 || expected == size) && size == job.getDownloadedSize())
    check(item.contentLength < 0 || item.contentLength == size)
    markInternet(file)
    // No REPLACE_EXISTING, even if a file appeared during the transfer.
    if (cancelled.get()) return "CANCELLED"
    Files.move(file, dest)
    return "DONE $size"
}

private suspend fun awaitTransfer(job: HttpDownloadJob): Boolean {
    if (cancelled.get()) return false
    job.resume()
    var paused = false
    var prevTime = System.nanoTime()
    var prevBytes = 0L
    var speed = 0L
    while (true) {
        if (cancelled.get()) return false
        val state = job.status.value
        if (state is DownloadJobStatus.Finished) return true
        if (state is DownloadJobStatus.Canceled && !paused) return false
        when (commands.poll()) {
            "PAUSE" -> if (!paused && job.supportsConcurrent == true &&
                state is DownloadJobStatus.Downloading) {
                job.pause()
                paused = true
                speed = 0L
            }
            "RESUME" -> if (paused) {
                job.resume()
                paused = false
                prevTime = System.nanoTime()
                prevBytes = job.getDownloadedSize()
                // resume() schedules a coroutine. Until it starts, the previous
                // Canceled state still describes the user's pause.
                while (job.status.value === state && !cancelled.get()) delay(20)
            }
        }
        // Parts are mutated by the engine's coroutine pool, not by this thread.
        val ranges = runCatching { job.getParts().map { it.from to it.howMuchProceed() } }
            .getOrNull()
        if (ranges != null) {
            val bytes = ranges.sumOf { it.second }
            val elapsed = System.nanoTime() - prevTime
            if (!paused && elapsed >= 500_000_000L) {
                speed = ((bytes - prevBytes).coerceAtLeast(0) * (1e9 / elapsed)).toLong()
                prevBytes = bytes
                prevTime += elapsed
            }
            val status = when {
                paused -> "PAUSED"
                job.supportsConcurrent == true && job.status.value is DownloadJobStatus.Downloading -> "ACTIVE"
                else -> "BUSY"
            }
            val parts = ranges.take(64).joinToString(" ") { (start, length) -> "$start $length" }
            emit("$status $bytes " + job.downloadItem.contentLength + " $speed " + ranges.size + " " + parts)
        }
        delay(200)
    }
}

private suspend fun serve(): String {
    val input = System.`in`.bufferedReader(Charsets.UTF_8)
    val link = requireNotNull(input.readLine()).toHttpUrl()
    require(link.username.isEmpty() && link.password.isEmpty() && link.fragment == null)
    val dest = Path.of(requireNotNull(input.readLine()))
    val expected = requireNotNull(input.readLine()).toLong()
    val etag = requireNotNull(input.readLine())
    require(dest.isAbsolute && dest.normalize() == dest && dest.fileName != null)
    require(dest.root.toString().matches(Regex("[A-Za-z]:\\\\")))
    require(Files.isDirectory(dest.parent) && Files.notExists(dest, NOFOLLOW_LINKS))
    thread(isDaemon = true, name = "CE8-control") {
        try {
            while (true) {
                val line = input.readLine() ?: break
                if (line == "CANCEL") break
                if (line == "PAUSE" || line == "RESUME") commands.put(line)
            }
        } finally {
            Requests.cancel()
        }
    }
    val temp = Files.createTempDirectory(dest.parent, ".ce8-")
    val result = try {
        transfer(link.toString(), dest, expected, etag, temp)
    } finally {
        // On Windows the last range writer may still be releasing its handle.
        // Only remove the two paths created for this transfer. Never recurse.
        for (attempt in 0..30) {
            try {
                Files.deleteIfExists(temp.resolve("payload.part"))
                Files.deleteIfExists(temp)
                break
            } catch (e: FileSystemException) {
                if (attempt == 30) throw e
                delay(50)
            }
        }
    }
    // A terminal record is a promise that cleanup has already finished.
    return result
}

fun main() {
    // ABDM diagnostics can include the source URL. Only numeric transfer
    // updates and fixed protocol messages may leave the worker.
    System.setOut(PrintStream(OutputStream.nullOutputStream()))
    System.setErr(PrintStream(OutputStream.nullOutputStream()))
    try {
        val result = runBlocking { serve() }
        emit(result)
        exitProcess(if (result.startsWith("ERROR ")) 1 else 0)
    } catch (e: Throwable) {
        emit(when (e) {
            is IOException -> "ERROR IO"
            is IllegalArgumentException -> "ERROR INVALID"
            is IllegalStateException -> "ERROR CHECK"
            else -> "ERROR WORKER"
        })
        exitProcess(1)
    }
}
