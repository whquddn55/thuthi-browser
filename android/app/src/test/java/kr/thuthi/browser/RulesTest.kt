package kr.thuthi.browser

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class RulesTest {
    @Test fun settings() {
        fun engine(saved: String) = UserData.settingsFrom(JSONObject(saved)).getString("searchEngine")
        assertEquals("google", engine("{}"))
        assertEquals("google", engine("""{"settings":{"searchEngine":"no such"}}"""))
        // Bing had been the default, and was saved without being chosen.
        assertEquals("google", engine("""{"settings":{"searchEngine":"bing"}}"""))
        assertEquals("naver", engine("""{"settings":{"searchEngine":"naver"}}"""))
        assertEquals("bing", engine("""{"version":${UserData.VERSION},"settings":{"searchEngine":"bing"}}"""))
        val kept = UserData.settingsFrom(JSONObject("""{"settings":{"textSize":130,"autoUpdate":false,"uiSize":7}}"""))
        assertEquals(listOf(130, false, 100), listOf("textSize", "autoUpdate", "uiSize").map { kept.get(it) })
    }

    @Test fun addresses() {
        val expected = mapOf(
            "example.com" to "https://example.com",
            "한글.한국/a b" to null,
            "한글.한국" to "https://한글.한국",
            "localhost:3000/a" to "http://localhost:3000/a",
            "nas:8080" to "http://nas:8080",
            "192.168.0.2" to "http://192.168.0.2",
            "[::1]:80" to "http://[::1]:80",
            "http://a.b" to "http://a.b",
            "about:blank" to "about:blank",
            "3.5" to null, "1.2.3" to null, "날씨" to null, "what is a.b" to null,
        )
        for ((typed, url) in expected) {
            if (url == null) assertTrue(typed, Urls.resolve(typed, "naver").startsWith("https://search.naver.com/"))
            else assertEquals(url, Urls.resolve(typed, "bing"))
        }
        assertEquals("https://www.bing.com/search?q=a%20b%26c", Urls.search("a b&c", "bing"))
        assertEquals("https://www.google.com/search?q=a", Urls.search("a", "google"))
    }

    @Test fun searchSuggestions() {
        for (typed in listOf("날씨", "서울 날씨 내일", "what is a.b", "c++", "3 + 4", "at 10:30")) assertTrue(typed, SearchWords.mayAsk(typed))
        for (typed in listOf("", "  ", "example.com", "example.c", "www.", "3.5", "localhost", "nas:8080", "https:", "http://a b", "tel:123", "javascript:alert 1", "note: buy milk",
            "me@example.com", "me@example.com hello", "a/b", "and/or this", "C:\\x", "a".repeat(101))) assertFalse(typed, SearchWords.mayAsk(typed))

        assertEquals("https://www.google.com/complete/search?client=chrome&ie=utf-8&oe=utf-8&q=%EB%82%A0%20a%26b", SearchWords.address("google", " 날 a&b"))
        assertEquals("https://api.bing.com/qsonhs.aspx?mkt=ko-KR&q=a", SearchWords.address("bing", "a"))
        assertTrue(SearchWords.address("naver", "a").startsWith("https://ac.search.naver.com/nx/ac?q=a&"))

        assertEquals(listOf("날씨예보", "날씨 서울"), SearchWords.parse("google", """["날씨",["날씨예보","https://www.weather.go.kr/","= 4","날씨 서울"],["","","",""],[],
            {"google:suggestrelevance":[4,3,2,1],"google:suggesttype":["QUERY","NAVIGATION","CALCULATOR","QUERY"]}]"""))
        assertEquals(listOf("날씨누리", "날씨"), SearchWords.parse("bing", """{"AS":{"Query":"날씨","Results":[{"Type":"VS","Suggests":[{"Txt":"날씨누리"},{"Txt":"weather.com"}]},
            {"Type":"AS","Suggests":[{"Txt":"날씨"},{"Txt":"날씨누리"},{"Sk":"no text"}]}]}}"""))
        assertEquals(listOf("날씨", "오늘날씨"), SearchWords.parse("naver", """{"query":["날씨"],"items":[[["날씨"],["오늘날씨"]]]}"""))
        for (engine in listOf("google", "bing", "naver")) for (text in listOf("", "<html>", "[]", "{}", "null", """["a",[]]""", """{"items":[]}""", """{"AS":{}}""")) {
            assertEquals(emptyList<String>(), SearchWords.parse(engine, text))
        }
        assertEquals(6, SearchWords.parse("naver", """{"items":[[${(1..20).joinToString(",") { "[\"a$it\"]" }}]]}""").size)
    }

    @Test fun shortcuts() {
        fun from(text: String) = UserData.shortcutsFrom(org.json.JSONArray(text))
        assertEquals(UserData.USUAL, UserData.shortcutsFrom(null))
        assertTrue(UserData.USUAL.all { UserData.shortcut(it.title, it.url) == it })
        // All were taken away: they do not come back.
        assertEquals(emptyList<Shortcut>(), from("[]"))
        assertEquals(listOf(Shortcut("A", "https://a.com/"), Shortcut("b.com", "https://b.com")),
            from("""[{"title":" A ","url":"https://a.com/"},{"title":"","url":"b.com"},{"title":"x","url":"javascript:alert(1)"},{"title":"y","url":"two words"},{"url":"${Urls.NEW_TAB}"},7]"""))
        for (bad in listOf("", "hello", "about:blank", "data:text/html,x", "file:///a", Urls.NEW_TAB, "https://", "http://a b/")) assertNull(bad, UserData.shortcut("x", bad))
        assertEquals(UserData.MOST_SHORTCUTS, from((1..30).joinToString(",", "[", "]") { """{"title":"$it","url":"https://$it.com"}""" }).size)
        assertTrue(UserData.settingsFrom(JSONObject()).getBoolean("searchSuggestions"))
        assertFalse(UserData.settingsFrom(JSONObject("""{"settings":{"searchSuggestions":false}}""")).getBoolean("searchSuggestions"))
    }

    @Test fun tabsInOrder() {
        val tabs = (1..6).map { Tab(it, it == 6) }
        tabs[0].group = 0; tabs[1].group = 2; tabs[2].group = 1; tabs[3].group = 2; tabs[4].group = 9 // of a group that is gone
        val groups = listOf(Group(1, "", "blue"), Group(2, "", "red"))
        assertEquals(listOf(3, 2, 4, 1, 5), Tabs.shown(tabs, groups, false).map { it.id })
        assertEquals(listOf(6), Tabs.shown(tabs, groups, true).map { it.id })
    }

    @Test fun origins() {
        assertEquals("https://a.com", Urls.origin("https://a.com:443/x?y={z}|#q"))
        assertEquals("http://a.com:8080", Urls.origin("http://user@a.com:8080/"))
        assertEquals("https://evil.com", Urls.origin("https://good.com@evil.com/"))
        assertEquals("https://evil.com", Urls.origin("https://evil.com\\@good.com/"))
        assertEquals("", Urls.origin("data:text/html,x"))
        assertEquals("", Urls.origin(Urls.NEW_TAB))
        assertTrue(Urls.acceptsPasswords("https://a.com"))
        assertTrue(Urls.acceptsPasswords("http://127.0.0.1:8000"))
        assertFalse(Urls.acceptsPasswords("http://a.com"))
        assertFalse(Urls.acceptsPasswords("http://127.evil.com"))
    }

    @Test fun failedPages() {
        val url = Urls.OWN + "failed?url=https%3A%2F%2Fa.com%2F%3Fq%3D1%2B1%26b"
        assertEquals("https://a.com/?q=1+1&b", Urls.failed(url))
        assertEquals("a.com/?q=1+1&b", Urls.display(url))
        assertNull(Urls.failed(Urls.OWN + "failed?url=javascript%3Aalert(1)"))
        assertEquals("", Urls.display(Urls.NEW_TAB))
    }

    @Test fun bookmarks() {
        val items = listOf(Favorite(1, 0, true, "일 & 놀이"), Favorite(2, 1, false, "<A>", "https://a.com/?x=1&y=2"),
            Favorite(3, 0, false, "B", "https://b.com/"))
        val again = Bookmarks.read(Bookmarks.write(items))
        assertEquals(items, again)
        assertTrue(Bookmarks.read("<DL><DT><A HREF=\"javascript:alert(1)\">x</A></DL>").isEmpty())
    }

    @Test fun vaultPasswords() {
        assertNotNull(Vault.weakness("short"))
        assertNotNull(Vault.weakness("aaaaaaaaaaaa"))
        assertNotNull(Vault.weakness("abcdefghijkl"))
        assertNull(Vault.weakness("correct horse"))
    }

    @Test fun sharedFavorites() {
        val mine = listOf(Favorite(5, 0, true, "News"), Favorite(3, 5, false, "BBC", "https://bbc.com/", "icon"),
            Favorite(4, 0, false, "", "https://b.com/"), Favorite(9, 5, false, "again", "https://bbc.com/"))
        val shared = SharedFavorites.of(mine)
        assertEquals(listOf("News", "BBC", "https://b.com/"), shared.map { it.title })
        assertEquals(shared, SharedFavorites.fromWire(SharedFavorites.toWire(shared)))
        assertEquals("\nNews\n\nNews\u001f\nBBC\nhttps://bbc.com/\n\nhttps://b.com/\nhttps://b.com/\n", SharedFavorites.text(shared))
        // The computer put a folder in front, renamed a page and took one away.
        val theirs = SharedFavorites.fromWire(org.json.JSONArray("""[{"t":"New"},{"t":"C","u":"https://c.com/","p":1},{"t":"News"},{"t":"B B C","u":"https://bbc.com/","p":3},{"t":"bad","u":"javascript:1"}]"""))
        val now = SharedFavorites.adopt(theirs, mine)
        assertEquals(listOf("New", "C", "News", "B B C"), now.map { it.title })
        assertEquals(listOf(5, 3), now.drop(2).map { it.id })
        assertEquals("icon", now[3].icon)
        assertEquals(5, now[3].parent)
        assertEquals(now[0].id, now[1].parent)
        assertEquals(theirs, SharedFavorites.of(now))
    }

    @Test fun tailscaleAddresses() {
        val own = { text: String -> Nearby.isTailscale(java.net.InetAddress.getByName(text)) }
        for (good in listOf("100.64.0.1", "100.127.255.254", "fd7a:115c:a1e0::1")) assertTrue(good, own(good))
        for (bad in listOf("100.63.0.1", "100.128.0.1", "10.0.0.1", "192.168.0.2", "127.0.0.1", "fd7a:115c:a1e1::1", "::1")) assertFalse(bad, own(bad))
    }

    @Test fun passwordFiles() {
        val read = PasswordFile.read("\uFEFFname,url,username,password,note\r\nShop,https://shop.example/in?x=1,hong,\"a,\"\"b\"\"\nc\",\r\n" +
            "App,android://x@app/,hong,pw,\r\nNone,https://none.example/,hong,,\r\nBare,https://bare.example,,비밀 pw")
        assertEquals(listOf("https://shop.example|hong|a,\"b\"\nc", "https://bare.example||비밀 pw"), read.map { "${it.origin}|${it.user}|${it.password}" })
        assertTrue(PasswordFile.read("a,b\n1,2").isEmpty())
        assertTrue(PasswordFile.read("").isEmpty())
    }

    @Test fun toolbars() {
        assertTrue(Toolbar.valid("back,forward,newTab,tabs,menu"))
        assertTrue(Toolbar.valid("menu"))
        for (bad in listOf("", "back,tabs", "menu,menu", "menu,nothing", "menu,back,forward,newTab,tabs,home,star,find")) assertFalse(Toolbar.valid(bad))
    }

    @Test fun logins() {
        for ((host, site) in listOf(".naver.com" to "naver.com", "nid.naver.com" to "naver.com", "www.shop.co.kr" to "shop.co.kr", "127.0.0.1" to "127.0.0.1", "localhost" to "localhost")) {
            assertEquals(site, SharedLogins.siteOf(host))
        }
        assertFalse(SharedLogins.shared(SharedLogins.siteOf("accounts.google.co.kr")))
        assertTrue(SharedLogins.better(setOf(), setOf("sid")))
        assertTrue(SharedLogins.better(setOf("JSESSIONID"), setOf("sid")))
        assertFalse(SharedLogins.better(setOf("sid"), setOf("sid"))) // logged in at both
        assertFalse(SharedLogins.better(setOf("sid", "seen"), setOf("seen"))) // logged out there
        assertFalse(SharedLogins.better(setOf("sid"), setOf("other")))

        val wide = SharedLogins.parse("sid=a=b; domain=.x.com; path=/in; expires=Wed, 30 Dec 2037 10:00:00 GMT; secure; httponly; samesite=lax", "www.x.com")!!
        assertEquals("sid=a=b; Path=/in; Domain=x.com; Expires=Wed, 30 Dec 2037 10:00:00 GMT; Secure; HttpOnly; SameSite=lax", SharedLogins.line(wide))
        assertEquals("sid=1; Path=/; HttpOnly", SharedLogins.line(SharedLogins.parse("sid=1; domain=www.x.com; path=/; httponly", "www.x.com")!!))
        assertTrue(SharedLogins.parse("__cf_bm=1; path=/", "x.com") == null)
    }

    @Test fun updates() {
        assertTrue(Updater.later("0.10.0", "0.9.9"))
        assertTrue(Updater.later("1.0", "0.9.9"))
        assertFalse(Updater.later("0.6.0", "0.6.0"))
        assertFalse(Updater.later("0.6", "0.6.0"))
        assertFalse(Updater.later("0.5.9", "0.6.0"))

        val file = org.json.JSONObject().put("url", "https://a.b/c.apk").put("size", 5).put("sha256", "a".repeat(64))
        fun sealed(file: org.json.JSONObject) = org.json.JSONObject()
            .put("data", """{"version":"0.7.0","page":"https://a.b/","files":{"android-arm64":$file}}""")
            .put("signature", java.util.Base64.getEncoder().encodeToString(ByteArray(64))).toString()
        assertEquals("0.7.0", Updater.parse(sealed(file), "android-arm64") { _, _ -> true }.version)
        fun refused(text: String, platform: String, signed: Boolean) =
            assertTrue(runCatching { Updater.parse(text, platform) { _, _ -> signed } }.isFailure)
        refused(sealed(file), "android-arm64", false)
        refused(sealed(file), "android-x64", true)
        refused(sealed(file.put("sha256", "../x")), "android-arm64", true)
    }

    @Test fun addressesForComputers() {
        assertEquals("https://naver.com/", Urls.forComputer("https://m.naver.com/"))
        assertEquals("https://blog.naver.com/a?b=m.c#d", Urls.forComputer("https://m.blog.naver.com/a?b=m.c#d"))
        assertEquals("https://ko.wikipedia.org/wiki/A", Urls.forComputer("https://ko.m.wikipedia.org/wiki/A"))
        assertEquals("http://site.test:8080/", Urls.forComputer("http://mobile.site.test:8080/"))
        for (none in listOf("https://naver.com/", "https://m.com/", "https://www.a.com/m.b.com/", "about:blank", "https://me.naver.com/")) assertNull(none, Urls.forComputer(none))
    }
}
