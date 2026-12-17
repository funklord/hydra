#include "kdbx_file.h"

#include <QUrl>

/// @pkg_optional libcrypto defines HYDRA_HAVE_CRYPTO
/// @pkg_optional zlib defines HYDRA_HAVE_ZLIB
// OpenSSL has Argon2 since 3.2, and all else a file takes but Salsa20, which is
// here: libsodium has that, and is not on a phone.
#ifdef HYDRA_HAVE_CRYPTO
#include <openssl/opensslv.h>
#endif
#if defined(HYDRA_HAVE_ZLIB) && defined(HYDRA_HAVE_CRYPTO) && \
    OPENSSL_VERSION_NUMBER >= 0x30200000L
#define HYDRA_HAVE_KDBX 1
#endif

#ifdef HYDRA_HAVE_KDBX

#include "kdbx.h"   // generated from src/wire/kdbx.situ

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>
#include <openssl/thread.h>
#include <zlib.h>

#include <QMutex>
#include <QThread>
#include <QTimeZone>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QtEndian>

#include <algorithm>
#include <functional>

namespace kdbx {

namespace {

// What a file may ask for. Its header is read before anything proves who
// wrote it, so it may ask for all the memory there is, or all week.
constexpr quint64 most_memory  = 4ULL << 30;
constexpr quint32 most_lanes   = 1024;   // KeePassXC gives a file one for each of its processors
constexpr quint64 most_passes  = 100000;
constexpr quint64 most_rounds  = 1000000000ULL;
// Memory gone over, all passes together: minutes, where a file KeePassXC makes
// asks for under a gigabyte. Hydra waits for it when it closes.
constexpr quint64 most_work    = 256ULL << 30;
constexpr qint64  most_xml     = 512LL << 20;
constexpr quint32 block_size   = 1 << 20;

const QByteArray aes256       = QByteArray::fromHex("31c1f2e6bf714350be5805216afc5aff");
const QByteArray chacha20     = QByteArray::fromHex("d6038a2b8b6f4cb5a524339a31dbb59a");
const QByteArray twofish      = QByteArray::fromHex("ad68f29f576f4bb9a36ad47af965346c");
const QByteArray aes_kdf_3    = QByteArray::fromHex("c9d9f39a628a4460bf740d08c18a4fea");
const QByteArray aes_kdf_4    = QByteArray::fromHex("7c02bb8279a74ac0927d114a00648238");
const QByteArray argon2d      = QByteArray::fromHex("ef636ddf8c29444b91f7a9a403e30a0c");
const QByteArray argon2id     = QByteArray::fromHex("9e298b1956db4773b23dfc3ec6f0a1e6");
const QByteArray no_uuid      = QByteArray(16, '\0');

enum : quint8 {
	field_end = 0, field_cipher = 2, field_compression = 3, field_master_seed = 4,
	field_transform_seed = 5, field_transform_rounds = 6, field_iv = 7, field_stream_key = 8,
	field_start_bytes = 9, field_stream_id = 10, field_kdf = 11,
	inner_stream_id = 1, inner_stream_key = 2, inner_binary = 3,
};
enum : quint32 { stream_none = 0, stream_salsa20 = 2, stream_chacha20 = 3 };

void wipe(QByteArray &b) {
	// `data()` would copy one that is shared, and wipe the copy.
	if (!b.isEmpty() && b.isDetached())
		OPENSSL_cleanse(b.data(), size_t(b.size()));
	b.clear();
}

const uchar *u(const QByteArray &b) { return reinterpret_cast<const uchar *>(b.constData()); }
uchar       *u(QByteArray &b) { return reinterpret_cast<uchar *>(b.data()); }

QByteArray random(int n) {
	QByteArray b(n, Qt::Uninitialized);
	// The one failure there is no going on from: a file written without it
	// would look encrypted.
	if (RAND_bytes(u(b), n) != 1)
		qFatal("kdbx: no random bytes from OpenSSL");
	return b;
}

QByteArray digest(const EVP_MD *md, std::initializer_list<QByteArray> parts) {
	QByteArray  out(EVP_MD_get_size(md), '\0');
	EVP_MD_CTX *c = EVP_MD_CTX_new();
	EVP_DigestInit_ex(c, md, nullptr);
	for (const QByteArray &p : parts)
		EVP_DigestUpdate(c, p.constData(), size_t(p.size()));
	EVP_DigestFinal_ex(c, u(out), nullptr);
	EVP_MD_CTX_free(c);
	return out;
}
QByteArray sha256(std::initializer_list<QByteArray> parts) { return digest(EVP_sha256(), parts); }
QByteArray sha512(std::initializer_list<QByteArray> parts) { return digest(EVP_sha512(), parts); }

QByteArray hmac256(const QByteArray &k, const QByteArray &data) {
	QByteArray out(32, '\0');
	HMAC(EVP_sha256(), k.constData(), int(k.size()), u(data), size_t(data.size()), u(out), nullptr);
	return out;
}

bool same(const QByteArray &a, const QByteArray &b) {
	return a.size() == b.size() && CRYPTO_memcmp(a.constData(), b.constData(), size_t(a.size())) == 0;
}

template <typename number>
QByteArray little(number n) {
	QByteArray b(int(sizeof n), '\0');
	qToLittleEndian(n, b.data());
	return b;
}

// Null where the padding is wrong or OpenSSL refuses.
bool crypt(const QByteArray &cipher, const QByteArray &k, const QByteArray &iv, const QByteArray &in,
           bool encrypt, QByteArray *out) {
	const EVP_CIPHER *c = nullptr;
	QByteArray        start = iv;
	if (cipher == aes256 && iv.size() == 16)
		c = EVP_aes_256_cbc();
	else if (cipher == chacha20 && iv.size() == 12) {
		c     = EVP_chacha20();
		start = little<quint32>(0) + iv;   // OpenSSL's takes the counter before the nonce
	}
	if (!c || k.size() != 32 || in.size() > (1LL << 30))
		return false;
	EVP_CIPHER_CTX *x = EVP_CIPHER_CTX_new();
	out->resize(in.size() + 32);
	int  n = 0, last = 0;
	bool ok = EVP_CipherInit_ex(x, c, nullptr, u(k), u(start), encrypt) == 1 &&
	          EVP_CipherUpdate(x, u(*out), &n, u(in), int(in.size())) == 1 &&
	          EVP_CipherFinal_ex(x, u(*out) + n, &last) == 1;
	EVP_CIPHER_CTX_free(x);
	out->resize(ok ? n + last : 0);
	return ok;
}

// Salsa20/20, Bernstein's specification: the block's 64 bytes of keystream.
// Only for version 3's inner stream, which hides passwords in memory and
// protects nothing else; test_vault holds it against libsodium's.
void salsa20_block(const QByteArray &k, const uchar nonce[8], quint64 block, uchar out[64]) {
	const auto word = [](const uchar *p) { return qFromLittleEndian<quint32>(p); };
	quint32    in[16];
	in[0]  = 0x61707865;
	in[5]  = 0x3320646e;
	in[10] = 0x79622d32;
	in[15] = 0x6b206574;
	for (int i = 0; i < 4; ++i) {
		in[1 + i]  = word(u(k) + 4 * i);
		in[11 + i] = word(u(k) + 16 + 4 * i);
	}
	in[6] = word(nonce);
	in[7] = word(nonce + 4);
	in[8] = quint32(block);
	in[9] = quint32(block >> 32);
	quint32 x[16];
	std::copy(in, in + 16, x);
	const auto turn = [](quint32 v, int by) { return v << by | v >> (32 - by); };
	const auto quarter = [&](int a, int b, int c, int d) {
		x[b] ^= turn(x[a] + x[d], 7);
		x[c] ^= turn(x[b] + x[a], 9);
		x[d] ^= turn(x[c] + x[b], 13);
		x[a] ^= turn(x[d] + x[c], 18);
	};
	for (int round = 0; round < 10; ++round) {
		quarter(0, 4, 8, 12);
		quarter(5, 9, 13, 1);
		quarter(10, 14, 2, 6);
		quarter(15, 3, 7, 11);
		quarter(0, 1, 2, 3);
		quarter(5, 6, 7, 4);
		quarter(10, 11, 8, 9);
		quarter(15, 12, 13, 14);
	}
	for (int i = 0; i < 16; ++i)
		qToLittleEndian<quint32>(x[i] + in[i], out + 4 * i);
}

// One keystream from beginning to end of the file, over the protected values
// in the order they stand in. It keeps a password out of a memory dump of the
// XML, and protects nothing the file's own encryption does not.
class inner_stream {
public:
	inner_stream(quint32 id, const QByteArray &k) : m_id(id) {
		if (id == stream_chacha20) {
			const QByteArray h = sha512({ k });
			m_ctx = EVP_CIPHER_CTX_new();
			const QByteArray start = little<quint32>(0) + h.mid(32, 12);
			EVP_EncryptInit_ex(m_ctx, EVP_chacha20(), nullptr, u(h), u(start));
		} else if (id == stream_salsa20) {
			m_key = sha256({ k });
		}
	}
	~inner_stream() {
		EVP_CIPHER_CTX_free(m_ctx);
		wipe(m_key);
	}
	inner_stream(const inner_stream &) = delete;
	inner_stream &operator=(const inner_stream &) = delete;
	static bool known(quint32 id) { return id == stream_salsa20 || id == stream_chacha20 || id == stream_none; }

	QByteArray over(const QByteArray &in) {
		QByteArray out = in;
		out.detach();
		if (in.isEmpty())
			return out;
		if (m_id == stream_chacha20) {
			int n = 0;
			EVP_EncryptUpdate(m_ctx, u(out), &n, u(in), int(in.size()));
		} else if (m_id == stream_salsa20) {
			static const uchar nonce[8] = { 0xE8, 0x30, 0x09, 0x4B, 0x97, 0x20, 0x5D, 0x2A };
			uchar stream[64];
			for (qsizetype i = 0; i < out.size(); ++i, ++m_at) {
				if (i == 0 || m_at % 64 == 0)
					salsa20_block(m_key, nonce, quint64(m_at / 64), stream);
				out[i] = char(uchar(out[i]) ^ stream[m_at % 64]);
			}
			OPENSSL_cleanse(stream, sizeof stream);
		}
		return out;
	}

private:
	quint32         m_id;
	EVP_CIPHER_CTX *m_ctx = nullptr;
	QByteArray      m_key;
	qint64          m_at = 0;
};

bool gunzip(const QByteArray &in, QByteArray *out) {
	z_stream z = {};
	if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK)
		return false;
	z.next_in  = const_cast<uchar *>(u(in));
	z.avail_in = uInt(in.size());
	QByteArray piece(1 << 18, Qt::Uninitialized);
	int        r = Z_OK;
	while (r == Z_OK && out->size() <= most_xml) {
		z.next_out  = u(piece);
		z.avail_out = uInt(piece.size());
		r = inflate(&z, Z_NO_FLUSH);
		out->append(piece.constData(), piece.size() - int(z.avail_out));
	}
	inflateEnd(&z);
	wipe(piece);
	return r == Z_STREAM_END;
}

QByteArray gzip(const QByteArray &in) {
	z_stream z = {};
	deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
	QByteArray out(qsizetype(deflateBound(&z, uLong(in.size()))) + 32, Qt::Uninitialized);
	z.next_in   = const_cast<uchar *>(u(in));
	z.avail_in  = uInt(in.size());
	z.next_out  = u(out);
	z.avail_out = uInt(out.size());
	const int r = deflate(&z, Z_FINISH);
	out.resize(r == Z_STREAM_END ? qsizetype(z.total_out) : 0);
	deflateEnd(&z);
	return out;
}

// --- situ's accessors, over part of a QByteArray ---

situ_view_t view_of(const QByteArray &in, qsizetype at, quint32 n) {
	situ_msg_t whole;
	situ_msg_init(&whole, const_cast<uint8_t *>(u(in)) + at, n);
	situ_view_t v = {};
	if (situ_view_at(&whole, 0, n, &v) != SITU_OK)
		v = {};
	return v;
}
QByteArray bytes_of(const uint8_t *p, quint32 n) {
	return QByteArray(reinterpret_cast<const char *>(p), qsizetype(n));
}

// The fields at `*at`, up to the one that ends them, and past it. `wide` is
// version 4's four-byte length.
bool read_fields(const QByteArray &in, qsizetype *at, bool wide, QList<QPair<quint8, QByteArray>> *out) {
	while (*at < in.size()) {
		const auto *p    = u(in) + *at;
		const auto  have = quint32(in.size() - *at);
		quint32     need = 0;
		if ((wide ? situ_kdbx_field_required(p, have, &need) : situ_kdbx3_field_required(p, have, &need)) != SITU_OK)
			return false;
		const situ_view_t v    = view_of(in, *at, need);
		const quint8      id   = wide ? situ_kdbx_field_id_get(v) : situ_kdbx3_field_id_get(v);
		const QByteArray  data = wide ? bytes_of(situ_kdbx_field_data_ptr(v), situ_kdbx_field_data_len(v))
		                              : bytes_of(situ_kdbx3_field_data_ptr(v), situ_kdbx3_field_data_len(v));
		*at += need;
		if (id == field_end)
			return true;
		*out << qMakePair(id, data);
	}
	return false;
}

QByteArray field(quint8 id, const QByteArray &data, bool wide) {
	return QByteArray(1, char(id)) +
	       (wide ? little<quint32>(quint32(data.size())) : little<quint16>(quint16(data.size()))) + data;
}

struct dictionary_item {
	quint8     type = 0;
	QByteArray name, value;
};
bool read_dictionary(const QByteArray &in, QList<dictionary_item> *out) {
	quint32 need = 0;
	if (situ_kdbx_dictionary_required(u(in), quint32(in.size()), &need) != SITU_OK ||
	    situ_kdbx_dictionary_major_get(view_of(in, 0, need)) != 1)
		return false;
	qsizetype at = need;
	while (at < in.size() && in[at] != '\0') {
		if (situ_kdbx_item_required(u(in) + at, quint32(in.size() - at), &need) != SITU_OK)
			return false;
		const situ_view_t v = view_of(in, at, need);
		*out << dictionary_item{ situ_kdbx_item_type_get(v),
		                         bytes_of(situ_kdbx_item_name_ptr(v), situ_kdbx_item_name_len(v)),
		                         bytes_of(situ_kdbx_item_value_ptr(v), situ_kdbx_item_value_len(v)) };
		at += need;
	}
	return at < in.size();
}
QByteArray value_of(const QList<dictionary_item> &items, const char *name) {
	for (const dictionary_item &i : items)
		if (i.name == name)
			return i.value;
	return {};
}
quint64 number_of(const QList<dictionary_item> &items, const char *name) {
	const QByteArray b = value_of(items, name);
	return b.size() == 8 ? qFromLittleEndian<quint64>(b.constData())
	     : b.size() == 4 ? qFromLittleEndian<quint32>(b.constData()) : 0;
}

// --- the key ---

// The password's hash made slow. Empty with `error` where it cannot be.
QByteArray transformed(const QByteArray &composite, const QByteArray &seed, quint64 rounds, QString *error) {
	if (seed.size() != 32 || rounds > most_rounds) {
		*error = QStringLiteral("This file's key derivation is damaged, or asks for more than any program would.");
		return {};
	}
	QByteArray      k = composite;
	k.detach();
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	EVP_EncryptInit_ex(c, EVP_aes_256_ecb(), nullptr, u(seed), nullptr);
	EVP_CIPHER_CTX_set_padding(c, 0);
	int n = 0;
	for (quint64 i = 0; i < rounds; ++i)
		EVP_EncryptUpdate(c, u(k), &n, u(k), 32);
	EVP_CIPHER_CTX_free(c);
	const QByteArray out = sha256({ k });
	wipe(k);
	return out;
}

QByteArray transformed(const QByteArray &composite, const QList<dictionary_item> &how, QString *error) {
	const QByteArray which = value_of(how, "$UUID");
	if (which == aes_kdf_4 || which == aes_kdf_3)
		return transformed(composite, value_of(how, "S"), number_of(how, "R"), error);
	if (which != argon2d && which != argon2id) {
		*error = QStringLiteral("This file's key is derived in a way Hydra does not know.");
		return {};
	}
	const quint64 memory = number_of(how, "M"), passes = number_of(how, "I"), lanes = number_of(how, "P");
	quint32       version = quint32(number_of(how, "V"));
	QByteArray    salt = value_of(how, "S"), secret = value_of(how, "K"), extra = value_of(how, "A");
	if (salt.size() < 8 || memory < 8192 || passes < 1 || lanes < 1 || memory > most_memory ||
	    passes > most_passes || memory * passes > most_work || lanes > most_lanes || (version != 0x13 && version != 0x10)) {
		*error = QStringLiteral("This file's key derivation is damaged, or asks for more than any program would.");
		return {};
	}
	quint32    kib = quint32(memory / 1024), times = quint32(passes), many = quint32(lanes);
	// The lanes decide the answer and the threads only how soon it comes.
	// **One at a time in the whole program**: OpenSSL's threads are one pool,
	// and two derivations at once each wait for the other's for ever (3.5.10,
	// 2026-12-17: both stood in its condition variable).
	static QMutex one_at_a_time;
	QMutexLocker  alone(&one_at_a_time);
	quint32       threads = quint32(qBound(1, qMin(int(many), QThread::idealThreadCount()), 16));
	if (threads > 1 && OSSL_set_max_threads(nullptr, threads) != 1)
		threads = 1;
	QByteArray pass = composite;
	pass.detach();
	QList<OSSL_PARAM> p{
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_PASSWORD, pass.data(), size_t(pass.size())),
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, salt.data(), size_t(salt.size())),
		OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ITER, &times),
		OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_MEMCOST, &kib),
		OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_LANES, &many),
		OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_THREADS, &threads),
		OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_VERSION, &version),
	};
	if (!secret.isEmpty())
		p << OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SECRET, secret.data(), size_t(secret.size()));
	if (!extra.isEmpty())
		p << OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_ARGON2_AD, extra.data(), size_t(extra.size()));
	p << OSSL_PARAM_construct_end();
	EVP_KDF     *kdf = EVP_KDF_fetch(nullptr, which == argon2d ? "ARGON2D" : "ARGON2ID", nullptr);
	EVP_KDF_CTX *ctx = kdf ? EVP_KDF_CTX_new(kdf) : nullptr;
	QByteArray   out(32, '\0');
	if (!ctx || EVP_KDF_derive(ctx, u(out), 32, p.constData()) != 1) {
		*error = ctx ? QStringLiteral("Argon2 could not run: this file asks for %1 MB of memory.").arg(memory >> 20)
		             : QStringLiteral("This OpenSSL has no Argon2, which this file's key takes.");
		out.clear();
	}
	EVP_KDF_CTX_free(ctx);
	EVP_KDF_free(kdf);
	wipe(pass);
	return out;
}

QByteArray block_key(const QByteArray &base, quint64 index) {
	return sha512({ little<quint64>(index), base });
}

// --- the XML ---

std::shared_ptr<element> made_element(const QString &name, const QString &text = {}) {
	auto e  = std::make_shared<element>();
	e->name = name;
	e->text = text;
	return e;
}

std::shared_ptr<element> read_xml(const QByteArray &xml, QString *error) {
	QXmlStreamReader                r(xml);
	std::shared_ptr<element>        root;
	QList<std::shared_ptr<element>> open;
	while (!r.atEnd()) {
		switch (r.readNext()) {
		case QXmlStreamReader::StartElement: {
			auto e = made_element(r.name().toString());
			for (const QXmlStreamAttribute &a : r.attributes())
				e->attributes << qMakePair(a.qualifiedName().toString(), a.value().toString());
			if (open.isEmpty())
				root = e;
			else
				open.last()->children << e;
			open << e;
			// Groups nest, and what walks them does so by recursion.
			if (open.size() > 400)
				r.raiseError(QStringLiteral("nested too deep"));
			break;
		}
		case QXmlStreamReader::Characters:
			if (!open.isEmpty())
				open.last()->text += r.text();
			break;
		case QXmlStreamReader::EndElement:
			// The spaces that lay the file out, beside elements.
			if (!open.last()->children.isEmpty())
				open.last()->text.clear();
			open.removeLast();
			break;
		default:
			break;
		}
	}
	if (r.hasError() || !root || root->name != QLatin1String("KeePassFile")) {
		*error = QStringLiteral("The file opened, and what is in it is damaged: %1.")
		           .arg(r.hasError() ? r.errorString() : QStringLiteral("not a KeePass document"));
		return nullptr;
	}
	return root;
}

// What XML 1.0 cannot hold at all: a file with one would be read by nobody.
QString xml_safe(const QString &text) {
	QString out;
	out.reserve(text.size());
	for (qsizetype i = 0; i < text.size(); ++i) {
		const ushort c = text[i].unicode();
		if (QChar::isHighSurrogate(c) && i + 1 < text.size() && text[i + 1].isLowSurrogate()) {
			out += text[i];
			out += text[++i];
		} else if (!QChar::isSurrogate(c) && c != 0xFFFE && c != 0xFFFF &&
		           (c >= 0x20 || c == '\t' || c == '\n' || c == '\r')) {
			out += text[i];
		}
	}
	return out;
}

void write_xml(QXmlStreamWriter &w, const element &e, int depth) {
	w.writeStartElement(e.name);
	for (const auto &a : e.attributes)
		w.writeAttribute(a.first, a.second);
	// A carriage return as it stands is read back as a line feed, by every
	// reader of XML; KeePass's own files have them. So by number.
	const QStringList lines = e.text.split(QLatin1Char('\r'));
	for (qsizetype i = 0; i < lines.size(); ++i) {
		if (i)
			w.writeEntityReference(QStringLiteral("#13"));
		if (!lines[i].isEmpty())
			w.writeCharacters(lines[i]);
	}
	for (const auto &c : e.children)
		write_xml(w, *c, depth + 1);
	w.writeEndElement();
}

void each(element &e, const std::function<void(element &)> &fn) {
	fn(e);
	for (const auto &c : std::as_const(e.children))
		each(*c, fn);
}

bool is_protected(const element &e) {
	return e.attribute("Protected").compare(QLatin1String("True"), Qt::CaseInsensitive) == 0;
}

// The same document, whatever the order of its attributes is.
bool equal(const element &a, const element &b) {
	if (a.name != b.name || a.text != b.text || a.bytes != b.bytes || a.attributes != b.attributes || a.children.size() != b.children.size())
		return false;
	for (qsizetype i = 0; i < a.children.size(); ++i)
		if (!equal(*a.children[i], *b.children[i]))
			return false;
	return true;
}

const QDateTime &year_one() {
	static const QDateTime t(QDate(1, 1, 1), QTime(0, 0), QTimeZone::UTC);
	return t;
}

}  // namespace

// --- element -----------------------------------------------------------------

element *element::child(const char *of) const {
	for (const auto &c : children)
		if (c->name == QLatin1String(of))
			return c.get();
	return nullptr;
}
element *element::made(const char *of) {
	if (element *there = child(of))
		return there;
	children << made_element(QLatin1String(of));
	return children.last().get();
}
QString element::text_of(const char *of) const {
	const element *c = child(of);
	return c ? c->text : QString();
}
QString element::attribute(const char *of) const {
	for (const auto &a : attributes)
		if (a.first == QLatin1String(of))
			return a.second;
	return {};
}
void element::set_attribute(const char *of, const QString &value) {
	for (auto &a : attributes)
		if (a.first == QLatin1String(of)) {
			a.second = value;
			return;
		}
	attributes << qMakePair(QString::fromLatin1(of), value);
}
std::shared_ptr<element> element::copy() const {
	auto e        = std::make_shared<element>();
	e->name       = name;
	e->attributes = attributes;
	e->text       = text;
	e->bytes      = bytes;
	for (const auto &c : children)
		e->children << c->copy();
	return e;
}

// --- key ---------------------------------------------------------------------

key::~key() {
	wipe(m_password);
	wipe(m_file);
}

void key::set_password(const QString &password) {
	wipe(m_password);
	if (password.isNull())
		return;
	QByteArray said = password.toUtf8();
	m_password = sha256({ said });
	wipe(said);
}

bool key::set_key_file(const QByteArray &contents, QString *error) {
	wipe(m_file);
	if (contents.size() == 32) {
		m_file = contents;
		return true;
	}
	if (contents.size() == 64) {
		const QByteArray raw = QByteArray::fromHex(contents);
		if (raw.size() == 32 && raw.toHex() == contents.toLower()) {
			m_file = raw;
			return true;
		}
	}
	QXmlStreamReader r(contents);
	if (r.readNextStartElement() && r.name() == QLatin1String("KeyFile")) {
		QString version, data, check;
		while (!r.atEnd()) {
			if (r.readNext() != QXmlStreamReader::StartElement)
				continue;
			if (r.name() == QLatin1String("Version"))
				version = r.readElementText().trimmed();
			else if (r.name() == QLatin1String("Data")) {
				check = r.attributes().value(QLatin1String("Hash")).toString();
				data  = r.readElementText();
			}
		}
		const bool second = version.startsWith(QLatin1String("2."));
		m_file = second ? QByteArray::fromHex(data.simplified().remove(QLatin1Char(' ')).toLatin1())
		                : QByteArray::fromBase64(data.trimmed().toLatin1());
		if (m_file.size() != 32 ||
		    (second && sha256({ m_file }).left(4).toHex() != check.trimmed().toLatin1().toLower())) {
			wipe(m_file);
			*error = QStringLiteral("That key file is damaged.");
			return false;
		}
		return true;
	}
	m_file = sha256({ contents });
	return true;
}

QByteArray key::composite() const {
	return sha256({ m_password, m_file });
}

// --- file --------------------------------------------------------------------

struct file::state {
	quint16    major = 4, minor = 0;
	QByteArray cipher;
	bool       zipped = true;
	QByteArray composite;        // what opened it
	QByteArray slow;             // that, made slow: what each save is made from
	QList<dictionary_item> kdf;  // version 4's
	QByteArray public_kdf;       // as it stands in the file, written back as it is
	QByteArray transform_seed;   // version 3's
	quint64    rounds = 0;
	QList<QPair<quint8, QByteArray>> others;   // header fields not known here
	quint32    stream = stream_chacha20;
	QList<QPair<quint8, QByteArray>> inner;    // version 4's attachments and the like
	std::shared_ptr<element>         xml;

	~state() {
		wipe(composite);
		wipe(slow);
		if (!xml)
			return;
		each(*xml, [](element &e) {
			if (is_protected(e) && !e.text.isEmpty() && e.text.isDetached())
				OPENSSL_cleanse(e.text.data(), size_t(e.text.size()) * sizeof(QChar));
			wipe(e.bytes);
		});
	}

	bool       derive(QString *error);
	bool       renew(QString *error);
	bool       read(const QByteArray &bytes, const QByteArray &with, const state *before, QString *error);
	bool       read_document(const QByteArray &xml_bytes, const QByteArray &stream_key, QString *error);
	QByteArray document(const QByteArray &stream_key) const;
	QByteArray write() const;

	QString when(const QDateTime &t) const;
	QDateTime when(const QString &text) const;
	void  touch(element &e, bool moved = false) const;
	element *root_group() const;
	element *found(const QByteArray &uuid, element **group = nullptr) const;
	entry    described(const element &e, const QString &group, bool in_bin) const;
	void     remember(element &e) const;
	void     set_string(element &e, const char *name, const QString &value) const;
};

file::file() = default;
file::~file() = default;
file::file(file &&) noexcept = default;
file &file::operator=(file &&) noexcept = default;

QString file::state::when(const QDateTime &t) const {
	if (major < 4)
		return t.toUTC().toString(Qt::ISODate);
	return QString::fromLatin1(little<qint64>(year_one().secsTo(t.toUTC())).toBase64());
}
QDateTime file::state::when(const QString &text) const {
	const QByteArray raw = QByteArray::fromBase64(text.toLatin1());
	if (major >= 4 && raw.size() == 8)
		return year_one().addSecs(qFromLittleEndian<qint64>(raw.constData()));
	return QDateTime::fromString(text, Qt::ISODate);
}

bool file::state::derive(QString *error) {
	slow = major < 4 ? transformed(composite, transform_seed, rounds, error) : transformed(composite, kdf, error);
	return !slow.isEmpty();
}

static QByteArray written_dictionary(const QByteArray &version, const QList<dictionary_item> &items) {
	QByteArray out = version;
	for (const dictionary_item &i : items)
		out += QByteArray(1, char(i.type)) + little<quint32>(quint32(i.name.size())) + i.name +
		       little<quint32>(quint32(i.value.size())) + i.value;
	return out + QByteArray(1, '\0');
}

// What must not be the same in two saves: the key's salt, as the format asks,
// and the size. A file's size tells one who can put something in it, and
// watch it, about what is beside that, since it is compressed; KeePassXC's
// answer is a value of random length, under this name, and it is ours
// (arXiv 2408.07054).
bool file::state::renew(QString *error) {
	const QByteArray seed = random(32);
	if (major < 4) {
		transform_seed = seed;
	} else {
		for (dictionary_item &i : kdf)
			if (i.name == "S")
				i.value = seed;
		public_kdf = written_dictionary(public_kdf.left(2), kdf);
	}
	element *data = xml->made("Meta")->made("CustomData");
	element *slug = nullptr;
	for (const auto &c : std::as_const(data->children))
		if (c->text_of("Key") == QLatin1String("KPXC_RANDOM_SLUG"))
			slug = c.get();
	if (!slug) {
		data->children << made_element(QStringLiteral("Item"));
		slug = data->children.last().get();
		slug->made("Key")->text = QStringLiteral("KPXC_RANDOM_SLUG");
	}
	const int length = 64 + uchar(random(1)[0]);
	slug->made("Value")->text = QString::fromLatin1(random(length).toHex());
	return derive(error);
}

bool file::state::read_document(const QByteArray &xml_bytes, const QByteArray &stream_key, QString *error) {
	xml = read_xml(xml_bytes, error);
	if (!xml)
		return false;
	inner_stream s(stream, stream_key);
	each(*xml, [&s](element &e) {
		if (!is_protected(e))
			return;
		QByteArray plain = s.over(QByteArray::fromBase64(e.text.toLatin1()));
		e.text = QString::fromUtf8(plain);
		if (e.text.toUtf8() != plain)
			e.bytes = plain;
		else
			wipe(plain);
	});
	return true;
}

QByteArray file::state::document(const QByteArray &stream_key) const {
	const std::shared_ptr<element> out = xml->copy();
	inner_stream s(stream, stream_key);
	each(*out, [&s](element &e) {
		if (is_protected(e)) {
			QByteArray plain = e.bytes.isEmpty() ? e.text.toUtf8() : e.bytes;
			e.text = QString::fromLatin1(s.over(plain).toBase64());
			wipe(plain);
		}
	});
	QByteArray       bytes;
	QXmlStreamWriter w(&bytes);
	w.writeStartDocument(QStringLiteral("1.0"), true);
	write_xml(w, *out, 0);
	w.writeEndDocument();
	return bytes;
}

bool file::state::read(const QByteArray &bytes, const QByteArray &with, const state *before, QString *error) {
	const QString damaged = QStringLiteral("This file is damaged: it ends early, or part of it was changed.");
	const QString wrong   = QStringLiteral("That does not open it: a wrong password or key file, or a damaged file.");
	quint32       need    = 0;
	if (situ_kdbx_signature_required(u(bytes), quint32(qMin<qsizetype>(bytes.size(), 1 << 30)), &need) != SITU_OK ||
	    situ_kdbx_signature_first_get(view_of(bytes, 0, need)) != 0x9AA2D903u) {
		*error = QStringLiteral("That is not a KeePass file.");
		return false;
	}
	const situ_view_t head = view_of(bytes, 0, need);
	major = situ_kdbx_signature_major_get(head);
	minor = situ_kdbx_signature_minor_get(head);
	if (situ_kdbx_signature_second_get(head) != 0xB54BFB67u || major < 3 || major > 4) {
		*error = QStringLiteral("That KeePass file is of a kind Hydra does not read: version %1.%2.").arg(major).arg(minor);
		return false;
	}
	if (bytes.size() > (1LL << 30)) {
		*error = QStringLiteral("That file is over a gigabyte.");
		return false;
	}
	const bool four = major == 4;
	qsizetype  at   = need;
	QList<QPair<quint8, QByteArray>> fields;
	if (!read_fields(bytes, &at, four, &fields)) {
		*error = damaged;
		return false;
	}
	const QByteArray header = bytes.left(at);
	QByteArray       master_seed, iv, stream_key, start_bytes;
	for (const auto &f : std::as_const(fields)) {
		const QByteArray &d      = f.second;
		const quint32     number = d.size() >= 4 ? qFromLittleEndian<quint32>(d.constData()) : 0;
		switch (f.first) {
		case field_cipher:      cipher = d; break;
		case field_compression: zipped = number == 1; break;
		case field_master_seed: master_seed = d; break;
		case field_iv:          iv = d; break;
		case field_transform_seed:   transform_seed = d; break;
		case field_transform_rounds: rounds = d.size() == 8 ? qFromLittleEndian<quint64>(d.constData()) : 0; break;
		case field_stream_key:  stream_key = d; break;
		case field_start_bytes: start_bytes = d; break;
		case field_stream_id:   stream = number; break;
		case field_kdf:         public_kdf = d; break;
		default:                others << f; break;
		}
	}
	if (cipher == twofish) {
		*error = QStringLiteral("This file is encrypted with Twofish, which Hydra cannot read. KeePassXC can change it "
		                        "to AES or ChaCha20, under Database Security.");
		return false;
	}
	if ((cipher != aes256 && cipher != chacha20) || master_seed.size() != 32 ||
	    (four && !read_dictionary(public_kdf, &kdf))) {
		*error = damaged;
		return false;
	}

	// Hashed plainly, so that damage is not taken for a wrong password.
	QByteArray seal;
	if (four) {
		if (situ_kdbx_seal_required(u(bytes) + at, quint32(bytes.size() - at), &need) != SITU_OK) {
			*error = damaged;
			return false;
		}
		const situ_view_t v = view_of(bytes, at, need);
		seal = bytes_of(situ_kdbx_seal_hmac_ptr(v), 32);
		at += need;
		if (!same(sha256({ header }), bytes_of(situ_kdbx_seal_hash_ptr(v), 32))) {
			*error = damaged;
			return false;
		}
	}

	composite = with;
	composite.detach();
	const bool as_before = before && before->major == major && before->composite == with &&
	                       (four ? before->public_kdf == public_kdf
	                             : before->transform_seed == transform_seed && before->rounds == rounds);
	if (as_before) {
		slow = before->slow;
		slow.detach();
	} else if (!derive(error)) {
		return false;
	}
	const QByteArray k = sha256({ master_seed, slow });

	QByteArray sealed, plain;
	if (four) {
		const QByteArray base = sha512({ master_seed, slow, QByteArray(1, '\1') });
		if (!same(hmac256(block_key(base, ~quint64(0)), header), seal)) {
			*error = wrong;
			return false;
		}
		for (quint64 i = 0;; ++i) {
			if (situ_kdbx_block_required(u(bytes) + at, quint32(bytes.size() - at), &need) != SITU_OK) {
				*error = damaged;
				return false;
			}
			const situ_view_t v    = view_of(bytes, at, need);
			const QByteArray  data = bytes_of(situ_kdbx_block_data_ptr(v), situ_kdbx_block_data_len(v));
			if (!same(hmac256(block_key(base, i), little<quint64>(i) + little<quint32>(quint32(data.size())) + data),
			          bytes_of(situ_kdbx_block_hmac_ptr(v), 32))) {
				*error = damaged;
				return false;
			}
			at += need;
			if (data.isEmpty())
				break;
			sealed += data;
		}
	} else {
		sealed = bytes.mid(at);
	}
	if (!crypt(cipher, k, iv, sealed, false, &plain)) {
		*error = four ? damaged : wrong;
		return false;
	}

	if (!four) {
		// The only proof of the key there is, and none of the header's.
		if (start_bytes.size() != 32 || !same(plain.left(32), start_bytes)) {
			*error = wrong;
			return false;
		}
		QByteArray joined;
		qsizetype  from = 32;
		for (;;) {
			if (situ_kdbx3_block_required(u(plain) + from, quint32(plain.size() - from), &need) != SITU_OK) {
				*error = damaged;
				return false;
			}
			const situ_view_t v    = view_of(plain, from, need);
			const QByteArray  data = bytes_of(situ_kdbx3_block_data_ptr(v), situ_kdbx3_block_data_len(v));
			from += need;
			if (data.isEmpty())
				break;
			if (!same(sha256({ data }), bytes_of(situ_kdbx3_block_hash_ptr(v), 32))) {
				*error = damaged;
				return false;
			}
			joined += data;
		}
		wipe(plain);
		plain = joined;
	}
	if (zipped) {
		QByteArray whole;
		if (!gunzip(plain, &whole)) {
			*error = damaged;
			return false;
		}
		wipe(plain);
		plain = whole;
		whole.clear();
	}
	qsizetype from = 0;
	if (four) {
		QList<QPair<quint8, QByteArray>> all;
		if (!read_fields(plain, &from, true, &all)) {
			*error = damaged;
			return false;
		}
		stream = stream_none;
		for (const auto &f : std::as_const(all)) {
			if (f.first == inner_stream_id && f.second.size() == 4)
				stream = qFromLittleEndian<quint32>(f.second.constData());
			else if (f.first == inner_stream_key)
				stream_key = f.second;
			else
				inner << f;
		}
	}
	if (!inner_stream::known(stream)) {
		*error = QStringLiteral("This file hides its passwords in a way Hydra does not know.");
		return false;
	}
	const bool ok = read_document(plain.mid(from), stream_key, error);
	wipe(plain);
	// Version 3's header is proved by nothing but this.
	if (ok && !four) {
		element *meta = xml->child("Meta");
		const QByteArray said = QByteArray::fromBase64(meta ? meta->text_of("HeaderHash").toLatin1() : QByteArray());
		if (!said.isEmpty() && !same(said, sha256({ header }))) {
			*error = damaged;
			return false;
		}
	}
	return ok;
}

QByteArray file::state::write() const {
	const bool       four = major == 4;
	const QByteArray master_seed = random(32), iv = random(cipher == chacha20 ? 12 : 16);
	const QByteArray stream_key = random(four ? 64 : 32), start_bytes = random(32);
	QByteArray       header = little<quint32>(0x9AA2D903u) + little<quint32>(0xB54BFB67u) +
	                          little<quint16>(minor) + little<quint16>(major);
	header += field(field_cipher, cipher, four);
	header += field(field_compression, little<quint32>(zipped ? 1 : 0), four);
	header += field(field_master_seed, master_seed, four);
	if (four) {
		header += field(field_iv, iv, true) + field(field_kdf, public_kdf, true);
	} else {
		header += field(field_transform_seed, transform_seed, false) +
		          field(field_transform_rounds, little<quint64>(rounds), false) + field(field_iv, iv, false) +
		          field(field_stream_key, stream_key, false) + field(field_start_bytes, start_bytes, false) +
		          field(field_stream_id, little<quint32>(stream), false);
	}
	for (const auto &f : others)
		header += field(f.first, f.second, four);
	header += field(field_end, "\r\n\r\n", four);

	const QByteArray k = sha256({ master_seed, slow });
	if (!four && xml->child("Meta"))
		xml->child("Meta")->made("HeaderHash")->text = QString::fromLatin1(sha256({ header }).toBase64());
	QByteArray plain;
	if (four) {
		plain += field(inner_stream_id, little<quint32>(stream), true) + field(inner_stream_key, stream_key, true);
		for (const auto &f : inner)
			plain += field(f.first, f.second, true);
		plain += field(field_end, {}, true);
	}
	plain += document(stream_key);
	if (zipped)
		plain = gzip(plain);
	if (plain.isEmpty())
		return {};
	if (!four) {
		QByteArray blocks = start_bytes;
		quint32    i      = 0;
		for (qsizetype from = 0; from < plain.size(); from += block_size, ++i) {
			const QByteArray data = plain.mid(from, block_size);
			blocks += little<quint32>(i) + sha256({ data }) + little<quint32>(quint32(data.size())) + data;
		}
		blocks += little<quint32>(i) + QByteArray(32, '\0') + little<quint32>(0);
		plain = blocks;
	}
	QByteArray sealed;
	const bool ok = crypt(cipher, k, iv, plain, true, &sealed);
	wipe(plain);
	if (!ok)
		return {};
	if (!four)
		return header + sealed;
	const QByteArray base = sha512({ master_seed, slow, QByteArray(1, '\1') });
	QByteArray       out  = header + sha256({ header }) + hmac256(block_key(base, ~quint64(0)), header);
	quint64          i    = 0;
	for (qsizetype from = 0;; from += block_size, ++i) {
		const QByteArray data = sealed.mid(from, block_size);
		const QByteArray size = little<quint32>(quint32(data.size()));
		out += hmac256(block_key(base, i), little<quint64>(i) + size + data) + size + data;
		if (data.isEmpty())
			break;
	}
	return out;
}

bool file::open(const QByteArray &bytes, const key &with, QString *error) {
	auto s = std::make_unique<state>();
	if (!s->read(bytes, with.composite(), nullptr, error))
		return false;
	m = std::move(s);
	return true;
}

bool file::reopen(const QByteArray &bytes, QString *error) {
	if (!m)
		return false;
	auto s = std::make_unique<state>();
	if (!s->read(bytes, m->composite, m.get(), error))
		return false;
	m = std::move(s);
	return true;
}

QByteArray file::save(QString *error) {
	if (!m) {
		*error = QStringLiteral("No file is open.");
		return {};
	}
	if (!m->renew(error))
		return {};
	const QByteArray out = m->write();
	// **Read back before anybody is given it.** It replaces the only copy of
	// somebody's passwords.
	state   back;
	QString why;
	if (out.isEmpty() || !back.read(out, m->composite, m.get(), &why) || !equal(*back.xml, *m->xml) ||
	    back.inner != m->inner) {
		qWarning("kdbx: what was written does not read back as what was meant: %s",
		         why.isEmpty() ? "the contents differ" : qPrintable(why));
		*error = QStringLiteral("The new file did not read back as it should, so nothing was saved.");
		return {};
	}
	return out;
}

QString file::about() const {
	if (!m)
		return {};
	const QByteArray kind = m->major < 4 ? aes_kdf_3 : value_of(m->kdf, "$UUID");
	return QStringLiteral("KDBX %1.%2, %3, %4").arg(m->major).arg(m->minor)
	  .arg(m->cipher == aes256 ? QLatin1String("AES-256") : QLatin1String("ChaCha20"),
	       kind == argon2d ? QLatin1String("Argon2d") : kind == argon2id ? QLatin1String("Argon2id")
	                                                                     : QLatin1String("AES-KDF"));
}

QString file::name() const {
	const element *meta = m ? m->xml->child("Meta") : nullptr;
	return meta ? meta->text_of("DatabaseName") : QString();
}

// --- entries -----------------------------------------------------------------

element *file::state::root_group() const {
	const element *root = xml->child("Root");
	return root ? root->child("Group") : nullptr;
}

// KeePassXC's settings for the browser, in an entry's or a folder's own data.
// 1 is yes, 0 is no, and -1 is not said, which a folder takes from the one it
// is in.
static int browser_says(const element &of, const char *name) {
	const element *data = of.child("CustomData");
	for (const auto &item : data ? data->children : QList<std::shared_ptr<element>>())
		if (item->text_of("Key") == QLatin1String(name)) {
			const QString v = item->text_of("Value");
			return v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0 ? 1
			     : v.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0 ? 0 : -1;
		}
	return -1;
}
static bool restricted(const element &group) {
	const element *data = group.child("CustomData");
	for (const auto &item : data ? data->children : QList<std::shared_ptr<element>>())
		if (item->text_of("Key") == QLatin1String("BrowserRestrictKey") && !item->text_of("Value").isEmpty())
			return true;
	return false;
}

entry file::state::described(const element &e, const QString &group, bool in_bin) const {
	entry out;
	out.uuid   = QByteArray::fromBase64(e.text_of("UUID").toLatin1());
	out.group  = group;
	out.in_bin = in_bin;
	out.hidden = browser_says(e, "BrowserHideEntry") == 1 || browser_says(e, "BrowserOnlyHttpAuth") == 1;
	for (const auto &c : e.children) {
		if (c->name != QLatin1String("String"))
			continue;
		const QString k = c->text_of("Key"), v = c->text_of("Value");
		if (k == QLatin1String("Title"))
			out.title = v;
		else if (k == QLatin1String("UserName"))
			out.login = v;
		else if (k == QLatin1String("Password"))
			out.password = v;
		else if (k == QLatin1String("URL"))
			out.url = v;
		else if (k == QLatin1String("Notes"))
			out.notes = v;
		else if (k.startsWith(QLatin1String("KP2A_URL")) && !v.isEmpty())
			out.more_urls << v;
	}
	if (const element *t = e.child("Times")) {
		out.modified = when(t->text_of("LastModificationTime"));
		out.expired  = t->text_of("Expires").compare(QLatin1String("True"), Qt::CaseInsensitive) == 0 &&
		               when(t->text_of("ExpiryTime")) < QDateTime::currentDateTimeUtc();
	}
	return out;
}

QList<entry> file::entries() const {
	QList<entry> out;
	element     *top = m ? m->root_group() : nullptr;
	if (!top)
		return out;
	const element *meta = m->xml->child("Meta");
	const QString  bin  = meta ? meta->text_of("RecycleBinUUID") : QString();
	// What the folders above say of each of the two, and whether one is kept for
	// a browser by name, which this is not.
	struct said { bool hide = false, only_http = false, kept = false; };
	const std::function<void(const element &, const QString &, bool, said)> walk =
	  [&](const element &g, const QString &path, bool in_bin, said of) {
		if (const int now = browser_says(g, "BrowserHideEntry"); now >= 0)
			of.hide = now == 1;
		if (const int now = browser_says(g, "BrowserOnlyHttpAuth"); now >= 0)
			of.only_http = now == 1;
		of.kept = of.kept || restricted(g);
		for (const auto &c : g.children) {
			if (c->name == QLatin1String("Entry")) {
				out << m->described(*c, path, in_bin);
				out.last().hidden = out.last().hidden || of.hide || of.only_http || of.kept;
			} else if (c->name == QLatin1String("Group")) {
				const QString called = c->text_of("Name");
				walk(*c, path.isEmpty() ? called : path + QLatin1String(" / ") + called,
				     in_bin || (!bin.isEmpty() && c->text_of("UUID") == bin), of);
			}
		}
	};
	walk(*top, {}, false, {});
	return out;
}

element *file::state::found(const QByteArray &uuid, element **group) const {
	const QString want = QString::fromLatin1(uuid.toBase64());
	element      *out  = nullptr;
	const std::function<void(element &)> walk = [&](element &g) {
		for (const auto &c : std::as_const(g.children)) {
			if (out)
				return;
			if (c->name == QLatin1String("Entry") && c->text_of("UUID") == want) {
				out = c.get();
				if (group)
					*group = &g;
			} else if (c->name == QLatin1String("Group")) {
				walk(*c);
			}
		}
	};
	if (element *top = root_group(); top && !uuid.isEmpty())
		walk(*top);
	return out;
}

element *file::document() const { return m ? m->xml.get() : nullptr; }

entry file::find(const QByteArray &uuid) const {
	const QList<entry> all = entries();
	for (const entry &e : all)
		if (e.uuid == uuid)
			return e;
	return {};
}

void file::state::touch(element &e, bool moved) const {
	element      *t   = e.made("Times");
	const QString now = when(QDateTime::currentDateTimeUtc());
	t->made(moved ? "LocationChanged" : "LastModificationTime")->text = now;
	t->made("LastAccessTime")->text = now;
}

void file::state::set_string(element &e, const char *name, const QString &value) const {
	const QString safe = xml_safe(value);
	element      *at   = nullptr;
	for (const auto &c : std::as_const(e.children))
		if (c->name == QLatin1String("String") && c->text_of("Key") == QLatin1String(name))
			at = c.get();
	if (!at) {
		auto s = made_element(QStringLiteral("String"));
		s->children << made_element(QStringLiteral("Key"), QLatin1String(name)) << made_element(QStringLiteral("Value"));
		at = s.get();
		// Before the history and the auto-type, where the other programs put it.
		qsizetype to = 0;
		for (qsizetype i = 0; i < e.children.size(); ++i)
			if (e.children[i]->name == QLatin1String("String") || e.children[i]->name == QLatin1String("Times"))
				to = i + 1;
		e.children.insert(to ? to : e.children.size(), s);
	}
	element *v = at->made("Value");
	// As the file says it is hidden, and a password whatever it says.
	if (QLatin1String(name) == QLatin1String("Password") && !is_protected(*v))
		v->set_attribute("Protected", QStringLiteral("True"));
	v->text = safe;
	v->bytes.clear();
}

// What it was, put in its history, which is kept to the file's own limits.
void file::state::remember(element &e) const {
	const std::shared_ptr<element> was = e.copy();
	was->children.removeIf([](const std::shared_ptr<element> &c) { return c->name == QLatin1String("History"); });
	element *h = e.made("History");
	h->children << was;
	const element *meta  = xml->child("Meta");
	bool           given = false;
	const int      most  = meta ? meta->text_of("HistoryMaxItems").toInt(&given) : 0;
	if (given && most >= 0)
		while (h->children.size() > most)
			h->children.removeFirst();
}

QByteArray file::add(const entry &e) {
	element *top = m ? m->root_group() : nullptr;
	if (!top)
		return {};
	const QByteArray uuid = random(16);
	const QString    now  = m->when(QDateTime::currentDateTimeUtc());
	auto n = made_element(QStringLiteral("Entry"));
	n->children << made_element(QStringLiteral("UUID"), QString::fromLatin1(uuid.toBase64()))
	            << made_element(QStringLiteral("IconID"), QStringLiteral("0"));
	element *t = n->made("Times");
	for (const char *of : { "LastModificationTime", "CreationTime", "LastAccessTime", "ExpiryTime", "LocationChanged" })
		t->made(of)->text = now;
	t->made("Expires")->text    = QStringLiteral("False");
	t->made("UsageCount")->text = QStringLiteral("0");
	m->set_string(*n, "Title", e.title);
	m->set_string(*n, "UserName", e.login);
	m->set_string(*n, "Password", e.password);
	m->set_string(*n, "URL", e.url);
	m->set_string(*n, "Notes", e.notes);
	// Entries stand before the groups in a group.
	qsizetype at = top->children.size();
	for (qsizetype i = 0; i < top->children.size(); ++i)
		if (top->children[i]->name == QLatin1String("Group")) {
			at = i;
			break;
		}
	top->children.insert(at, n);
	return uuid;
}

bool file::change(const entry &e) {
	element *at = m ? m->found(e.uuid) : nullptr;
	if (!at)
		return false;
	const entry was = m->described(*at, {}, false);
	if (was.title == e.title && was.login == e.login && was.password == e.password && was.url == e.url &&
	    was.notes == e.notes)
		return true;
	m->remember(*at);
	if (was.title != e.title)
		m->set_string(*at, "Title", e.title);
	if (was.login != e.login)
		m->set_string(*at, "UserName", e.login);
	if (was.password != e.password)
		m->set_string(*at, "Password", e.password);
	if (was.url != e.url)
		m->set_string(*at, "URL", e.url);
	if (was.notes != e.notes)
		m->set_string(*at, "Notes", e.notes);
	m->touch(*at);
	return true;
}

bool file::remove(const QByteArray &uuid) {
	element *group = nullptr;
	element *at    = m ? m->found(uuid, &group) : nullptr;
	if (!at)
		return false;
	std::shared_ptr<element> held;
	for (qsizetype i = 0; i < group->children.size(); ++i)
		if (group->children[i].get() == at)
			held = group->children.takeAt(i);
	element      *meta = m->xml->made("Meta");
	element      *top  = m->root_group();
	const bool    bins = meta->text_of("RecycleBinEnabled").compare(QLatin1String("False"), Qt::CaseInsensitive) != 0;
	const QString bin  = meta->text_of("RecycleBinUUID");
	bool          in_bin = false;
	element      *to     = nullptr;
	const std::function<void(element &, bool)> walk = [&](element &g, bool inside) {
		inside = inside || (!bin.isEmpty() && g.text_of("UUID") == bin);
		if (&g == group)
			in_bin = inside;
		if (!bin.isEmpty() && g.text_of("UUID") == bin)
			to = &g;
		for (const auto &c : std::as_const(g.children))
			if (c->name == QLatin1String("Group"))
				walk(*c, inside);
	};
	walk(*top, false);
	const QString now = m->when(QDateTime::currentDateTimeUtc());
	if (!bins || in_bin) {
		// Gone, and said to be, or a merge brings it back from another copy.
		auto gone = made_element(QStringLiteral("DeletedObject"));
		gone->children << made_element(QStringLiteral("UUID"), QString::fromLatin1(uuid.toBase64()))
		               << made_element(QStringLiteral("DeletionTime"), now);
		m->xml->made("Root")->made("DeletedObjects")->children << gone;
		return true;
	}
	if (!to) {
		const QString id = QString::fromLatin1(random(16).toBase64());
		auto g = made_element(QStringLiteral("Group"));
		g->children << made_element(QStringLiteral("UUID"), id) << made_element(QStringLiteral("Name"), QStringLiteral("Recycle Bin"))
		            << made_element(QStringLiteral("IconID"), QStringLiteral("43"));
		element *t = g->made("Times");
		for (const char *of : { "LastModificationTime", "CreationTime", "LastAccessTime", "ExpiryTime", "LocationChanged" })
			t->made(of)->text = now;
		t->made("Expires")->text    = QStringLiteral("False");
		t->made("UsageCount")->text = QStringLiteral("0");
		g->made("IsExpanded")->text      = QStringLiteral("True");
		g->made("EnableAutoType")->text  = QStringLiteral("False");
		g->made("EnableSearching")->text = QStringLiteral("False");
		top->children << g;
		to = g.get();
		meta->made("RecycleBinEnabled")->text = QStringLiteral("True");
		meta->made("RecycleBinUUID")->text    = id;
		meta->made("RecycleBinChanged")->text = now;
	}
	m->touch(*held, /*moved=*/true);
	to->children << held;
	return true;
}

static bool cheap = false;
void cheap_for_test(bool on) { cheap = on; }

file file::create(const key &with, const QString &name, QString *error) {
	file f;
	f.m = std::make_unique<state>();
	state &s = *f.m;
	s.cipher    = aes256;
	s.composite = with.composite();
	s.stream    = stream_chacha20;
	// The memory and the passes KeePassXC starts from.
	s.kdf = { { 0x42, "$UUID", argon2id },
	          { 0x42, "S", random(32) },
	          { 0x04, "P", little<quint32>(2) },
	          { 0x05, "M", little<quint64>(cheap ? 1ULL << 20 : 64ULL << 20) },
	          { 0x05, "I", little<quint64>(cheap ? 1 : 10) },
	          { 0x04, "V", little<quint32>(0x13) } };
	s.public_kdf = written_dictionary(QByteArray("\x00\x01", 2), s.kdf);
	if (!s.derive(error)) {
		f.m.reset();
		return f;
	}
	const QString now = s.when(QDateTime::currentDateTimeUtc());
	s.xml = made_element(QStringLiteral("KeePassFile"));
	element *meta = s.xml->made("Meta");
	meta->made("Generator")->text           = QStringLiteral("Hydra");
	meta->made("DatabaseName")->text        = xml_safe(name);
	meta->made("DatabaseNameChanged")->text = now;
	meta->made("MasterKeyChanged")->text    = now;
	meta->made("MasterKeyChangeRec")->text  = QStringLiteral("-1");
	meta->made("MasterKeyChangeForce")->text = QStringLiteral("-1");
	element *hide = meta->made("MemoryProtection");
	for (const char *of : { "ProtectTitle", "ProtectUserName", "ProtectPassword", "ProtectURL", "ProtectNotes" })
		hide->made(of)->text = QLatin1String(of) == QLatin1String("ProtectPassword") ? QStringLiteral("True")
		                                                                              : QStringLiteral("False");
	meta->made("RecycleBinEnabled")->text = QStringLiteral("True");
	meta->made("RecycleBinUUID")->text    = QString::fromLatin1(no_uuid.toBase64());
	meta->made("RecycleBinChanged")->text = now;
	meta->made("HistoryMaxItems")->text   = QStringLiteral("10");
	meta->made("HistoryMaxSize")->text    = QStringLiteral("6291456");
	element *top = s.xml->made("Root")->made("Group");
	top->made("UUID")->text = QString::fromLatin1(random(16).toBase64());
	top->made("Name")->text = name.isEmpty() ? QStringLiteral("Root") : xml_safe(name);
	element *t = top->made("Times");
	for (const char *of : { "LastModificationTime", "CreationTime", "LastAccessTime", "ExpiryTime", "LocationChanged" })
		t->made(of)->text = now;
	t->made("Expires")->text    = QStringLiteral("False");
	t->made("UsageCount")->text = QStringLiteral("0");
	s.xml->child("Root")->made("DeletedObjects");
	return f;
}

bool supported() { return true; }

QByteArray salsa20(const QByteArray &key, quint64 block) {
	static const uchar nonce[8] = { 0xE8, 0x30, 0x09, 0x4B, 0x97, 0x20, 0x5D, 0x2A };
	QByteArray         out(64, '\0');
	salsa20_block(key, nonce, block, u(out));
	return out;
}

}  // namespace kdbx

#else

// Without the libraries there is nothing that opens one, and each says so.
namespace kdbx {

namespace {
QString why_not() { return QStringLiteral("This build of Hydra lacks what opening a KeePass file takes."); }
}

struct file::state {};
key::~key() = default;
void       key::set_password(const QString &) {}
bool       key::set_key_file(const QByteArray &, QString *error) { *error = why_not(); return false; }
QByteArray key::composite() const { return {}; }
file::file() = default;
file::~file() = default;
file::file(file &&) noexcept = default;
file &file::operator=(file &&) noexcept = default;
file file::create(const key &, const QString &, QString *error) { *error = why_not(); return {}; }
bool file::open(const QByteArray &, const key &, QString *error) { *error = why_not(); return false; }
bool file::reopen(const QByteArray &, QString *error) { *error = why_not(); return false; }
QByteArray   file::save(QString *error) { *error = why_not(); return {}; }
QString      file::name() const { return {}; }
QString      file::about() const { return {}; }
QList<entry> file::entries() const { return {}; }
entry        file::find(const QByteArray &) const { return {}; }
element     *file::document() const { return nullptr; }
QByteArray   file::add(const entry &) { return {}; }
bool         file::change(const entry &) { return false; }
bool         file::remove(const QByteArray &) { return false; }
bool         supported() { return false; }
void         cheap_for_test(bool) {}
QByteArray   salsa20(const QByteArray &, quint64) { return {}; }

}  // namespace kdbx

#endif

namespace kdbx {

whose is_for(const QString &entry_url, const QString &origin) {
	const QString said = entry_url.trimmed();
	const QUrl    page(origin);
	// Without a scheme it is a secure page that is meant, or what is taken for
	// one: a password kept for `bank.example` is not for its plain twin.
	const QUrl want(said.contains(QLatin1String("://")) ? said : QLatin1String("https://") + said);
	if (said.isEmpty() || !want.isValid() || want.host().isEmpty() || page.host().isEmpty())
		return whose::nobodys;
	const auto port = [](const QUrl &u) {
		return u.port(u.scheme() == QLatin1String("https") ? 443 : u.scheme() == QLatin1String("http") ? 80 : -1);
	};
	if (want.scheme() != page.scheme() || port(want) != port(page))
		return whose::nobodys;
	const QString w = want.host().toLower(), h = page.host().toLower();
	// One under it only where the entry names a whole site: not an address in
	// numbers, and not a name of one word, which would be every `.com`.
	if (h == w || (w.contains(QLatin1Char('.')) && (h == QLatin1String("www.") + w || w == QLatin1String("www.") + h)))
		return whose::itself;
	return w.contains(QLatin1Char('.')) && h.endsWith(QLatin1Char('.') + w) ? whose::under : whose::nobodys;
}

}  // namespace kdbx
