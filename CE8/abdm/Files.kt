package ir.amirab.util.osfileutil

import java.io.File

// The headless engine may only prepare files. The Win32 host owns all shell actions.
actual fun getPlatformFileUtil(): FileUtils = object : FileUtils {
    override fun openFile(file: File) = false
    override fun openFileWith(file: File) = false
    override fun openFolderOfFile(file: File) = false
    override fun openFolder(folder: File) = false
    override fun canWriteInThisFolder(folder: String) = File(folder).run { isDirectory && canWrite() }
    override fun isRemovableStorage(path: String) = false
}
