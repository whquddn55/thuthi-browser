package kr.thuthi.browser

import com.goterl.lazysodium.LazySodiumAndroid
import com.goterl.lazysodium.SodiumAndroid
import java.security.SecureRandom

/** What the vault and the link to the desktop browser have in common; there it is Monocypher. */
object Crypto {
    const val KEY = 32
    private const val NONCE = 24
    private const val MAC = 16

    val sodium: SodiumAndroid by lazy { LazySodiumAndroid(SodiumAndroid()).sodium }

    fun random(size: Int) = ByteArray(size).also { SecureRandom().nextBytes(it) }

    /** nonce + mac + ciphertext (XChaCha20-Poly1305). */
    fun seal(key: ByteArray, plain: ByteArray, about: ByteArray): ByteArray {
        val nonce = random(NONCE)
        val cipher = ByteArray(plain.size)
        val mac = ByteArray(MAC)
        val ok = sodium.crypto_aead_xchacha20poly1305_ietf_encrypt_detached(cipher, mac, null, plain,
            plain.size.toLong(), about, about.size.toLong(), null, nonce, key)
        check(ok == 0)
        return nonce + mac + cipher
    }

    fun open(key: ByteArray, sealed: ByteArray, about: ByteArray): ByteArray? {
        val size = sealed.size - NONCE - MAC
        if (size < 0) return null
        val plain = ByteArray(size)
        val ok = sodium.crypto_aead_xchacha20poly1305_ietf_decrypt_detached(plain, null,
            sealed.copyOfRange(NONCE + MAC, sealed.size), size.toLong(),
            sealed.copyOfRange(NONCE, NONCE + MAC), about, about.size.toLong(),
            sealed.copyOfRange(0, NONCE), key)
        return if (ok == 0) plain else null
    }

    /** BLAKE2b. With a |key| only who has it can tell what comes out. */
    fun hash(text: ByteArray, size: Int, key: ByteArray? = null): ByteArray {
        val out = ByteArray(size)
        check(sodium.crypto_generichash(out, size, text, text.size.toLong(), key, key?.size ?: 0) == 0)
        return out
    }
}
