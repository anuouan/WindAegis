 /*
 * Copyright 2020, WindTerm.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "Cryptographic.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QRandomGenerator>

#include <mbedtls/cipher.h>

constexpr int AES_256_IV_LENGTH			= 16;
constexpr int AES_256_KEY_LENGTH		= 32;
constexpr int PBKDF2_LENGTH				= AES_256_IV_LENGTH + AES_256_KEY_LENGTH;
constexpr int PBKDF2_ITERATION_COUNT	= 100000;

QByteArray Cryptographic::decrypt(const QByteArray &data, const QByteArray &pbkdf2) {
	return doCrypt(QByteArray::fromBase64(data), Cryptographic::key(pbkdf2), Cryptographic::iv(pbkdf2), 0);
}

QByteArray Cryptographic::doCrypt(QByteArray data, const QByteArray &key, const QByteArray &iv, int enc) {
	if (key.length() != AES_256_KEY_LENGTH || iv.length() != AES_256_IV_LENGTH) {
		return QByteArray();
	}

	const mbedtls_cipher_info_t *cipherInfo =
		mbedtls_cipher_info_from_type(MBEDTLS_CIPHER_AES_256_CBC);
	if (cipherInfo == nullptr) {
		return QByteArray();
	}

	mbedtls_cipher_context_t ctx;
	mbedtls_cipher_init(&ctx);

	int rc = mbedtls_cipher_setup(&ctx, cipherInfo);
	if (rc == 0) {
		rc = mbedtls_cipher_setkey(
			&ctx,
			reinterpret_cast<const unsigned char *>(key.constData()),
			key.length() * 8,
			enc ? MBEDTLS_ENCRYPT : MBEDTLS_DECRYPT
		);
	}
	if (rc == 0) {
		rc = mbedtls_cipher_set_iv(
			&ctx,
			reinterpret_cast<const unsigned char *>(iv.constData()),
			iv.length()
		);
	}
	if (rc == 0) {
		rc = mbedtls_cipher_reset(&ctx);
	}

	const int blockSize = static_cast<int>(mbedtls_cipher_get_block_size(&ctx));
	QByteArray crypted(data.length() + blockSize + 16, '\0');
	size_t totalLength = 0;

	if (rc == 0) {
		size_t olen = 0;
		rc = mbedtls_cipher_update(
			&ctx,
			reinterpret_cast<const unsigned char *>(data.constData()),
			static_cast<size_t>(data.length()),
			reinterpret_cast<unsigned char *>(crypted.data()),
			&olen
		);
		totalLength += olen;
	}
	if (rc == 0) {
		size_t olen = 0;
		rc = mbedtls_cipher_finish(
			&ctx,
			reinterpret_cast<unsigned char *>(crypted.data()) + totalLength,
			&olen
		);
		totalLength += olen;
	}

	mbedtls_cipher_free(&ctx);

	if (rc != 0) {
		return QByteArray();
	}

	crypted.resize(static_cast<int>(totalLength));
	return crypted;
}

QByteArray Cryptographic::encrypt(const QByteArray &data, const QByteArray &pbkdf2) {
	QByteArray encrypted = doCrypt(data, Cryptographic::key(pbkdf2), Cryptographic::iv(pbkdf2), 1);
	return encrypted.toBase64();
}

QByteArray Cryptographic::iv(const QByteArray &pbkdf2) {
	Q_ASSERT(pbkdf2.length() == PBKDF2_LENGTH);
	return QByteArray::fromRawData(pbkdf2.constData() + AES_256_KEY_LENGTH, AES_256_IV_LENGTH);
}

QByteArray Cryptographic::key(const QByteArray &pbkdf2) {
	Q_ASSERT(pbkdf2.length() == PBKDF2_LENGTH);
	return QByteArray::fromRawData(pbkdf2.constData(), AES_256_KEY_LENGTH);
}

namespace {

// HMAC over a Qt supported digest. Qt's QMessageAuthenticationCode does not
// handle the SHA-3 block size (72 bytes for SHA3-512) on all Qt 5 releases,
// so the construction is implemented explicitly here.
QByteArray hmacSha3_512(const QByteArray &key, const QByteArray &message) {
	constexpr int BLOCK_SIZE = 72;	// SHA3-512 rate: 576 bits
	constexpr int DIGEST_SIZE = 64;
	Q_UNUSED(DIGEST_SIZE)

	QByteArray normalizedKey = key;
	if (normalizedKey.size() > BLOCK_SIZE) {
		normalizedKey = QCryptographicHash::hash(normalizedKey, QCryptographicHash::Sha3_512);
	}
	normalizedKey.append(QByteArray(BLOCK_SIZE - normalizedKey.size(), '\0'));

	QByteArray innerPad(BLOCK_SIZE, '\x36');
	QByteArray outerPad(BLOCK_SIZE, '\x5c');
	for (int i = 0; i < BLOCK_SIZE; i++) {
		innerPad[i] = static_cast<char>(innerPad[i] ^ normalizedKey[i]);
		outerPad[i] = static_cast<char>(outerPad[i] ^ normalizedKey[i]);
	}

	const QByteArray innerHash = QCryptographicHash::hash(innerPad + message, QCryptographicHash::Sha3_512);
	return QCryptographicHash::hash(outerPad + innerHash, QCryptographicHash::Sha3_512);
}

} // namespace

QByteArray Cryptographic::pbkdf2(const QByteArray &password, const QByteArray &salt) {
	constexpr int DIGEST_SIZE = 64;	// SHA3-512 output

	QByteArray derivedKey;
	derivedKey.reserve(PBKDF2_LENGTH);

	for (quint32 blockIndex = 1; derivedKey.size() < PBKDF2_LENGTH; blockIndex++) {
		QByteArray blockSalt = salt;
		blockSalt.append(static_cast<char>((blockIndex >> 24) & 0xFF));
		blockSalt.append(static_cast<char>((blockIndex >> 16) & 0xFF));
		blockSalt.append(static_cast<char>((blockIndex >> 8) & 0xFF));
		blockSalt.append(static_cast<char>(blockIndex & 0xFF));

		QByteArray u = hmacSha3_512(password, blockSalt);
		QByteArray t = u;

		for (int iteration = 1; iteration < PBKDF2_ITERATION_COUNT; iteration++) {
			u = hmacSha3_512(password, u);
			for (int i = 0; i < DIGEST_SIZE; i++) {
				t[i] = static_cast<char>(t[i] ^ u[i]);
			}
		}

		derivedKey.append(t);
	}

	derivedKey.truncate(PBKDF2_LENGTH);
	return derivedKey;
}

QByteArray Cryptographic::salt() {
	QByteArray number = QByteArray::number(QRandomGenerator::system()->generate64());
	QByteArray numberHash = QCryptographicHash::hash(number, QCryptographicHash::Sha512);
	return numberHash.toBase64();
}
