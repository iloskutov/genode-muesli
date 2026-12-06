/*
 * \brief  The idle timeout of the screen, for the Settings app
 * \author Ivan Loskutov
 * \date   2026-12-06
 *
 * The lock screen turns the panel off and locks after 'idle_s' seconds
 * without touch or key: its config in the option muesli_gui has the
 * image's value, /model/child/lock (written by 'lf screen' as well) the one
 * set since. The status is part of the report "settings":
 *
 *   + screen | timeout_s: 30
 *
 * 0 is never. The request 'screen_timeout' with 'seconds' (0 or 5 to
 * 86400) writes /model/child/lock, the PIN in it stays.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _SCREEN_H_
#define _SCREEN_H_

/* sculpt_manager includes */
#include <vfs.h>

/* local includes */
#include <request.h>

namespace Chacheli { class Screen; }


class Chacheli::Screen : Noncopyable
{
	public:

		using Answer = Request::Answer;
		using State  = Request::State;

		struct Observer : Interface { virtual void screen_changed() = 0; };

		static constexpr char const *lock_path   = "/model/child/lock";
		static constexpr char const *option_path = "/model/option/muesli_gui";

		enum { MIN_S = 5, MAX_S = 24*3600 };

	private:

		using Pin = String<16>;

		Allocator   &_alloc;
		Sculpt::Vfs &_vfs;
		Observer    &_observer;

		char _buf[256] { };

		bool _with_file(char const *path, auto const &fn)
		{
			bool found = false;
			try {
				File_content const content { _alloc, _vfs._root, path,
				                             File_content::Limit { 16*1024 } };
				content.node([&] (Node const &node) { found = true; fn(node); });
			}
			catch (...) { }
			return found;
		}

		void _handle(Node const &) { _observer.screen_changed(); }

		Sculpt::Vfs::Handler<Screen> _lock_handler {
			_vfs, lock_path, *this, &Screen::_handle };

		Sculpt::Vfs::Handler<Screen> _option_handler {
			_vfs, option_path, *this, &Screen::_handle };

		unsigned _timeout_s()
		{
			unsigned s = 0;
			_with_file(option_path, [&] (Node const &option) {
				option.for_each_sub_node("child", [&] (Node const &child) {
					if (child.attribute_value("name", String<16>()) == "lock")
						child.with_optional_sub_node("config", [&] (Node const &config) {
							s = config.attribute_value("idle_s", 0u); }); }); });

			_with_file(lock_path, [&] (Node const &lock) {
				s = lock.attribute_value("idle_s", s); });
			return s;
		}

		Answer _set(Request::Value const &seconds)
		{
			unsigned s = 0;
			if (ascii_to(seconds.string(), s) != seconds.length() - 1
			 || (s && (s < MIN_S || s > MAX_S)))
				return { State::FAILED, "the timeout is 0 (never) or 5 to 86400 s" };

			Pin pin { };
			_with_file(lock_path, [&] (Node const &lock) {
				pin = lock.attribute_value("pin", Pin()); });

			Generator::Result const result =
				Generator::generate({ _buf, sizeof(_buf) }, "lock", [&] (Generator &g) {
					if (pin.valid()) g.attribute("pin", pin);
					g.attribute("idle_s", s); });

			bool const ok = result.convert<bool>(
				[&] (size_t num_bytes) {
					try {
						New_file file { _vfs._root, lock_path, { } };
						return file.append(_buf, num_bytes) == New_file::Append_result::OK;
					}
					catch (...) { return false; } },
				[&] (Buffer_error) { return false; });

			if (!ok)
				return { State::FAILED, { "cannot write ", lock_path } };

			return { State::DONE, { "screen timeout ", s } };
		}

	public:

		Screen(Allocator &alloc, Sculpt::Vfs &vfs, Observer &observer)
		: _alloc(alloc), _vfs(vfs), _observer(observer) { }

		/**
		 * Perform a request of the screen, false if 'request' is none
		 */
		bool perform(Request const &request, Answer &answer)
		{
			if (request.action != "screen_timeout")
				return false;

			answer = _set(request.seconds);
			return true;
		}

		void gen_status(Generator &g)
		{
			g.node("screen", [&] { g.attribute("timeout_s", _timeout_s()); });
		}
};

#endif /* _SCREEN_H_ */
