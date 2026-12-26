package kr.thuthi.browser

import com.google.mlkit.common.model.DownloadConditions
import com.google.mlkit.nl.translate.TranslateLanguage
import com.google.mlkit.nl.translate.Translation
import com.google.mlkit.nl.translate.Translator as Engine
import com.google.mlkit.nl.translate.TranslatorOptions
import org.json.JSONArray
import org.json.JSONObject

/** Translates on the phone; page.js decides what and puts the answers in place. */
class Translator {
    private var engine: Engine? = null
    private var pair = ""

    fun knows(language: String) = code(language) != null
    private fun code(language: String) = TranslateLanguage.fromLanguageTag(if (language.startsWith("zh")) "zh" else language)

    /** Loads what is needed, which has to be downloaded the first time. */
    fun prepare(from: String, to: String, then: (Boolean) -> Unit) {
        val source = code(from)
        val target = code(to)
        if (source == null || target == null || source == target) return then(false)
        if (pair != "$source>$target") {
            engine?.close()
            engine = Translation.getClient(TranslatorOptions.Builder().setSourceLanguage(source).setTargetLanguage(target).build())
            pair = "$source>$target"
        }
        val current = engine ?: return then(false)
        current.downloadModelIfNeeded(DownloadConditions.Builder().build())
            .addOnSuccessListener { then(current === engine) }
            .addOnFailureListener { then(false) }
    }

    fun answer(tab: Tab, request: String, reply: (String) -> Unit) {
        val current = engine ?: return
        if (tab.translated.isEmpty()) return
        val o = try { JSONObject(request) } catch (_: Exception) { return }
        val texts = o.optJSONArray("texts") ?: return
        val done = arrayOfNulls<String>(texts.length())
        var left = done.size
        for (i in done.indices) {
            val text = texts.getString(i)
            current.translate(text).addOnCompleteListener {
                done[i] = if (it.isSuccessful) it.result else text
                if (--left == 0) reply(JSONObject().put("id", o.getInt("id")).put("texts", JSONArray(done)).toString())
            }
        }
    }
}
