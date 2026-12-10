package com.K1rAQu.Machlator

/**
 * A release of Machlator on GitHub, as the launcher's own update needs it ([AppUpdate]). Android-free: the PC test
 * (tests/test_library/run_launcher_logic_test.py) checks the version order and which releases are refused.
 */
class AppRelease(val version: String, val page: String, val url: String, val size: Long, val sha256: String) {
    class Asset(val name: String, val url: String, val size: Long, val digest: String)

    companion object {
        const val REPO = "K1rAQu/Machlator"
        private const val DOWNLOADS = "https://github.com/$REPO/releases/download/"
        private const val MAX_SIZE = 512L shl 20

        /** "v0.3.10" or "0.3.10" as numbers, null for anything else. */
        fun numbers(version: String): List<Int>? {
            val parts = version.removePrefix("v").split('.')
            val n = parts.mapNotNull { p -> p.takeIf { it.isNotEmpty() && it.all { c -> c in '0'..'9' } }?.toIntOrNull() }
            return n.takeIf { it.size == parts.size }
        }

        /** Whether version [a] comes after [b], by numbers (0.3.10 after 0.3.9). False when either is not a version. */
        fun newer(a: String, b: String): Boolean {
            val x = numbers(a) ?: return false
            val y = numbers(b) ?: return false
            for (i in 0 until maxOf(x.size, y.size)) {
                val d = x.getOrElse(i) { 0 }.compareTo(y.getOrElse(i) { 0 })
                if (d != 0) return d > 0
            }
            return false
        }

        /**
         * The release with tag [tag], or null when it cannot be installed from here: no version in the tag, no file
         * "Machlator-<version>.apk" of this repository, or no SHA-256 from GitHub to check the download against.
         */
        fun of(tag: String, assets: List<Asset>): AppRelease? {
            if (numbers(tag) == null) return null
            val version = tag.removePrefix("v")
            val a = assets.firstOrNull { it.name == "Machlator-$version.apk" } ?: return null
            val sha = a.digest.lowercase().removePrefix("sha256:")
            if (!Regex("[0-9a-f]{64}").matches(sha) || a.size !in 1..MAX_SIZE || !a.url.startsWith(DOWNLOADS)) return null
            return AppRelease(version, "https://github.com/$REPO/releases/tag/$tag", a.url, a.size, sha)
        }
    }
}
