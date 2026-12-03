/*
 * \brief  The switch of mobile data
 * \author Ivan Loskutov
 * \date   2026-12-03
 *
 * Chacheli is the one producer of telephony's channel 'data_request'
 * (its report 'data_request', /report/channel/data_request), which
 * telephony's modem_link follows:
 *
 *   data_request | seq: 4 | enabled: yes
 *
 * The requests 'data_on' and 'data_off' (of lf and of the Settings app,
 * 'settings.h') report it with the next 'seq', taken over from the channel
 * after a restart of Chacheli. They are refused while telephony reports no
 * 'network_state' (/report/channel/network_state): no telephony is
 * installed.
 *
 * Whether data is on is telephony's to tell: modem_link switches it off
 * at every start, and its 'network_state' has 'data: on' while it is on.
 * 'gen_status' generates that state for the Settings app:
 *
 *   mobile | status: registered | operator: NXM | technology: LTE | bars: 3
 *          | data: on | data_state: active
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _MOBILE_DATA_H_
#define _MOBILE_DATA_H_

/* Genode includes */
#include <os/reporter.h>

/* sculpt_manager includes */
#include <vfs.h>

/* local includes */
#include <request.h>

namespace Chacheli { class Mobile_data; }


class Chacheli::Mobile_data : Noncopyable
{
	public:

		using Answer = Request::Answer;
		using State  = Request::State;

		struct Observer : Interface { virtual void mobile_changed() = 0; };

		static constexpr char const *state_path   = "/report/channel/network_state";
		static constexpr char const *request_path = "/report/channel/data_request";

	private:

		Allocator   &_alloc;
		Sculpt::Vfs &_vfs;
		Observer    &_observer;

		Expanding_reporter _reporter;

		unsigned _seq = 0;

		/**
		 * Call 'fn(Node const &)' with the content of 'path', return false
		 * if there is no such file
		 */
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

		void _handle(Node const &) { _observer.mobile_changed(); }

		Sculpt::Vfs::Handler<Mobile_data> _state_handler {
			_vfs, state_path, *this, &Mobile_data::_handle };

		Answer _switch(bool enabled)
		{
			if (!_with_file(state_path, [] (Node const &) { }))
				return { State::FAILED, "no telephony (no network_state)" };

			_reporter.generate([&] (Generator &g) {
				g.attribute("seq",     ++_seq);
				g.attribute("enabled", enabled); });

			return { State::DONE, { "mobile data ", enabled ? "on" : "off" } };
		}

	public:

		Mobile_data(Env &env, Allocator &alloc, Sculpt::Vfs &vfs, Observer &observer)
		:
			_alloc(alloc), _vfs(vfs), _observer(observer),
			_reporter(env, "data_request", "data_request")
		{
			/* the requests of a predecessor */
			_with_file(request_path, [&] (Node const &request) {
				_seq = request.attribute_value("seq", 0u); });
		}

		/**
		 * Perform a request of mobile data, false if 'request' is none
		 */
		bool perform(Request const &request, Answer &answer)
		{
			if      (request.action == "data_on")  answer = _switch(true);
			else if (request.action == "data_off") answer = _switch(false);
			else return false;

			return true;
		}

		void gen_status(Generator &g)
		{
			_with_file(state_path, [&] (Node const &state) {
				g.node("mobile", [&] {
					g.node_attributes(state);
					if (!state.has_attribute("data"))
						g.attribute("data", "off"); }); });
		}
};

#endif /* _MOBILE_DATA_H_ */
