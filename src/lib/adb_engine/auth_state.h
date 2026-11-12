/*
 * \brief  Which hosts the adb engine trusts
 * \author Ivan Loskutov
 * \date   2026-11-12
 *
 * The public keys of the trusted hosts are lines of a file ("<base64>
 * user@host", the format of Android's adb_keys) in a VFS of their own,
 * which also holds the random device for the tokens:
 *
 *   + auth | keys: /keys/adb_keys
 *     + vfs
 *       + dir dev  | + jitterentropy random
 *       + dir keys | + fs
 *
 * A host whose key is not trusted is reported as request, to be answered by
 * the lock screen ("auth_request" report, "auth_answer" ROM):
 *
 *   auth_request | id: 3 | host: user@pc | fingerprint: AB:CD:...
 *   auth_answer  | id: 3 | allow: yes | always: yes
 *
 * 'always' appends the key to the file and trusts it from then on; without
 * it only the connection that asked is let in.
 *
 * A request belongs to the connection that offered the key: it is dropped
 * when that connection ends or starts anew ('connection_reset'), so an
 * answer never lets another host in. A connection asks once, and while a
 * request waits, further keys are ignored: the question the user reads
 * cannot change. A key the user denied is not asked for again. What a host
 * may send as its name is reduced to printable characters.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _ADB_ENGINE__AUTH_STATE_H_
#define _ADB_ENGINE__AUTH_STATE_H_

#include <adb/auth.h>
#include <base/attached_rom_dataspace.h>
#include <os/reporter.h>
#include <os/vfs.h>
#include <util/reconstructible.h>

namespace Adb { class Auth_state; }


class Adb::Auth_state : Genode::Noncopyable
{
	public:

		enum class Answer { NONE, ALLOW, DENY };

	private:

		using Public_key = Auth::Public_key;
		using Path       = Genode::Directory::Path;
		using Host       = Genode::String<64>;
		using Line       = Genode::String<1024>;   /* key text, 700 + comment */

		enum { MAX_KEYS = 16 };

		Genode::Env &_env;

		Genode::Constructible<Genode::Root_directory> _vfs { };

		Path const _keys_path;

		Genode::Constructible<Public_key> _keys[MAX_KEYS];
		unsigned _key_count = 0;

		unsigned char _token[Auth::TOKEN_SIZE] { };
		bool          _token_valid = false;

		/* a key offered by the host, waiting for the user */
		Genode::Constructible<Public_key> _pending { };
		Line     _pending_text { };
		Host     _pending_host { };
		unsigned _pending_id = 0;
		unsigned _next_id    = 1;

		/* this connection got its question already */
		bool _asked = false;

		/* keys the user denied, not asked for again */
		enum { MAX_DENIED = 8 };
		Genode::Constructible<Public_key> _denied[MAX_DENIED];
		unsigned _denied_next = 0;

		bool _was_denied(Public_key const &key) const
		{
			for (unsigned i = 0; i < MAX_DENIED; i++)
				if (_denied[i].constructed() && *_denied[i] == key) return true;
			return false;
		}

		/* what a host may name itself: printable ASCII without HID's separator */
		static bool _plain(char c) { return c >= 0x20 && c < 0x7f && c != '|'; }

		Genode::Expanding_reporter _request { _env, "auth_request", "auth_request" };

		Genode::Attached_rom_dataspace _answer { _env, "auth_answer" };

		static Path _rel(Path const &path)
		{
			char const *s = path.string();
			while (*s == '/') s++;
			return Path(s);
		}

		bool _trusted(Public_key const &key) const
		{
			for (unsigned i = 0; i < _key_count; i++)
				if (*_keys[i] == key) return true;
			return false;
		}

		void _add(Public_key const &key)
		{
			if (key.valid() && !_trusted(key) && _key_count < MAX_KEYS)
				_keys[_key_count++].construct(key);
		}

		void _load(Genode::Allocator &alloc)
		{
			if (!_vfs->file_exists(_keys_path))
				return;

			try {
				Genode::File_content const content(alloc, *_vfs, _keys_path,
				                                   Genode::File_content::Limit { 64*1024 });
				content.for_each_line<Line>([&] (Line const &line) {
					_add(Public_key(line.string(), unsigned(line.length() - 1))); });
			}
			catch (...) {
				Genode::error("adb: cannot read ", _keys_path); }
		}

		void _store(Line const &text)
		{
			try {
				Genode::Append_file file(*_vfs, _keys_path, Genode::Vfs::Timestamp { });
				file.append(text.string(), text.length() - 1);
				file.append("\n", 1);
			}
			catch (...) {
				Genode::error("adb: cannot write ", _keys_path); }
		}

		void _report()
		{
			_request.generate([&] (Genode::Generator &g) {
				if (!_pending.constructed())
					return;
				char fp[Auth::FINGERPRINT_LEN];
				_pending->fingerprint(fp);
				g.attribute("id",          _pending_id);
				g.attribute("host",        _pending_host);
				g.attribute("fingerprint", (char const *)fp);
			});
		}

	public:

		/**
		 * Constructor
		 *
		 * \param auth         the <auth> node of the engine's config
		 * \param answer_sigh  signal on a new answer of the user
		 */
		Auth_state(Genode::Env &env, Genode::Allocator &alloc, Genode::Node const &auth,
		           Genode::Signal_context_capability answer_sigh)
		:
			_env(env),
			_keys_path(_rel(auth.attribute_value("keys", Path("adb_keys"))))
		{
			auth.with_sub_node("vfs",
				[&] (Genode::Node const &vfs) { _vfs.construct(env, alloc, vfs); },
				[&] { _vfs.construct(env, alloc, Genode::Node()); });

			_load(alloc);
			_answer.sigh(answer_sigh);
			_report();
			Genode::log("adb: ", _key_count, " trusted host key(s)");
		}

		/**
		 * New random token for AUTH(TOKEN), false if the random device fails
		 */
		bool new_token()
		{
			/* no token at all rather than a predictable one */
			_token_valid = false;

			try {
				Genode::Readonly_file const random(*_vfs, Path("dev/random"));

				/* a random device may return fewer bytes per read */
				Genode::size_t n = 0;
				for (unsigned tries = 0; n < sizeof(_token) && tries < 64; tries++)
					n += random.read(Genode::Readonly_file::At { 0 },
					                 Genode::Byte_range_ptr((char *)_token + n,
					                                        sizeof(_token) - n));
				_token_valid = (n == sizeof(_token));
			}
			catch (...) { }

			if (!_token_valid)
				Genode::error("adb: no random token (dev/random), no host is accepted");
			return _token_valid;
		}

		Genode::Const_byte_range_ptr token() const
		{
			return Genode::Const_byte_range_ptr((char const *)_token, sizeof(_token));
		}

		/**
		 * Whether 'sig' is the current token signed by a trusted key
		 */
		bool trusted_signature(Genode::Const_byte_range_ptr const &sig) const
		{
			if (!_token_valid)
				return false;

			for (unsigned i = 0; i < _key_count; i++)
				if (_keys[i]->verify(_token, Auth::TOKEN_SIZE,
				                     (unsigned char const *)sig.start,
				                     unsigned(sig.num_bytes)))
					return true;
			return false;
		}

		/**
		 * The connection ended or starts anew: its request is void
		 */
		void connection_reset()
		{
			_asked = false;
			if (!_pending.constructed())
				return;

			Genode::log("adb: ", _pending_host, " is gone, its request is dropped");
			_pending.destruct();
			_report();
		}

		/**
		 * The host offers its public key ("<base64> user@host"): ask the user
		 */
		void request(Genode::Const_byte_range_ptr const &text)
		{
			/* one question per connection, and never a second one on top */
			if (_asked || _pending.constructed())
				return;

			/* the text may end with a NUL and a line break */
			Genode::size_t len = 0;
			while (len < text.num_bytes && text.start[len]
			    && text.start[len] != '\n' && text.start[len] != '\r') len++;

			if (len >= Line::capacity()) {
				Genode::warning("adb: the host offered an oversized key");
				return;
			}

			/* the line goes into the key file as it is */
			char line[Line::capacity()] { };
			for (Genode::size_t i = 0; i < len; i++)
				line[i] = _plain(text.start[i]) ? text.start[i] : '?';

			Public_key const key(line, unsigned(len));
			if (!key.valid()) {
				Genode::warning("adb: the host offered an invalid key");
				return;
			}

			_asked = true;

			if (_was_denied(key)) {
				Genode::log("adb: a host offered a key that was denied before");
				return;
			}

			Genode::size_t host = 0;
			while (host < len && line[host] != ' ') host++;
			_pending_host = (host + 1 < len)
			              ? Host(Genode::Cstring(line + host + 1, len - host - 1))
			              : Host("unknown host");

			_pending.construct(key);
			_pending_text = Line(Genode::Cstring(line, len));
			_pending_id   = _next_id++;
			_report();

			char fp[Auth::FINGERPRINT_LEN];
			key.fingerprint(fp);
			Genode::log("adb: ", _pending_host, " asks for access, key ",
			            Genode::Cstring(fp));
		}

		/**
		 * The user's answer to the pending request, if there is one
		 *
		 * ALLOW lets the connection in that asked, see 'connection_reset'.
		 */
		Answer take_answer()
		{
			_answer.update();

			if (!_pending.constructed())
				return Answer::NONE;

			Genode::Node const answer = _answer.node();
			if (answer.attribute_value("id", 0u) != _pending_id)
				return Answer::NONE;

			bool const allow  = answer.attribute_value("allow",  false);
			bool const always = answer.attribute_value("always", false);

			if (allow && always) {
				_add(*_pending);
				_store(_pending_text);
			}
			if (!allow) {
				_denied[_denied_next].construct(*_pending);
				_denied_next = (_denied_next + 1) % MAX_DENIED;
			}

			Genode::log("adb: ", _pending_host, allow ? " allowed" : " denied",
			            (allow && always) ? " (always)" : "");

			_pending.destruct();
			_report();
			return allow ? Answer::ALLOW : Answer::DENY;
		}
};

#endif /* _ADB_ENGINE__AUTH_STATE_H_ */
