package kr.thuthi.browser

/** Passwords another browser wrote into a CSV file. The same rules as ReadPasswordsCsv in host/views/browser_import.cpp. */
object PasswordFile {
    class Entry(val origin: String, val user: String, val password: String)

    fun read(text: String): List<Entry> {
        val lines = lines(text.removePrefix("\uFEFF"))
        val head = lines.firstOrNull()?.map { it.trim().lowercase() } ?: return emptyList()
        fun column(vararg names: String) = head.indexOfFirst { it in names }
        val url = column("url", "website", "login_uri", "origin")
        val user = column("username", "login_username", "user", "email")
        val password = column("password", "login_password")
        if (url < 0 || password < 0) return emptyList()
        return lines.drop(1).map { line ->
            Entry(Urls.origin(line.getOrElse(url) { "" }.trim()), line.getOrElse(user) { "" }, line.getOrElse(password) { "" })
        }.filter { it.origin.isNotEmpty() && it.password.isNotEmpty() }
    }

    // Quotes around what has commas, lines or quotes in it, and those doubled.
    private fun lines(text: String): List<List<String>> {
        val lines = mutableListOf<List<String>>()
        var line = mutableListOf<String>()
        val value = StringBuilder()
        var quoted = false
        fun end() {
            line += value.toString()
            value.clear()
        }
        var i = 0
        while (i < text.length) {
            val c = text[i++]
            when {
                quoted && c != '"' -> value.append(c)
                quoted && i < text.length && text[i] == '"' -> value.append(text[i++])
                quoted -> quoted = false
                c == '"' -> quoted = true
                c == ',' -> end()
                c == '\n' -> {
                    end()
                    lines += line
                    line = mutableListOf()
                }
                c != '\r' -> value.append(c)
            }
        }
        if (value.isNotEmpty() || line.isNotEmpty()) {
            end()
            lines += line
        }
        return lines
    }
}
