/*
 * \brief  The channels of the Settings app
 * \author Ivan Loskutov
 * \date   2026-12-03
 *
 * The Settings app changes the system through Chacheli as lf does, over
 * three channels of the system's report server, which 'lf depot install'
 * grants only as a permission (not 'system', the name of Sculpt's system
 * state, a ROM of the model server):
 *
 *   settings_request  the app's report (/report/channel/settings_request):
 *                     a request in the protocol of 'request.h', its own ids
 *   settings_answer   Chacheli's answers to them (a 'Requests' of its own)
 *   settings          what the app shows: the version of the image, the
 *                   phone's model ('model' of /model/manager), the storage
 *                   in use (Chacheli's report 'storage'), WiFi ('wifi.h')
 *                   mobile data ('mobile_data.h'), the screen's idle
 *                   timeout ('screen.h'), and GNSS ('gnss.h')
 *
 *   settings | version: 26.04 | model: Pixel 7 | storage: store
 *   + wifi   | driver: on | state: connected | ssid: Home | ...
 *     + accesspoint | ssid: Home | protection: WPA2 | quality: 70 | saved: yes
 *     + saved       | ssid: Home | protection: WPA2
 *   + mobile | status: registered | operator: NXM | data: on | ...
 *   + screen | timeout_s: 30
 *   + gnss   | enabled: yes | fix: 3d | used: 8 | visible: 12
 *
 * The app may ask for the WiFi, the mobile-data, the screen, and the GNSS
 * actions only; the WiFi, mobile-data, and GNSS ones are those of lf as well. 'settings' is reported anew only if its content
 * changed (the router reports its state every few seconds).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _SETTINGS_H_
#define _SETTINGS_H_

/* local includes */
#include <wifi.h>
#include <mobile_data.h>
#include <screen.h>
#include <gnss.h>

namespace Chacheli { class Settings; }


class Chacheli::Settings : Action, Wifi::Observer, Mobile_data::Observer,
                           Screen::Observer, Gnss::Observer
{
	public:

		using Version = String<16>;

		static constexpr char const *request_path = "/report/channel/settings_request";

	private:

		using Answer = Request::Answer;
		using State  = Request::State;
		using Value  = String<64>;

		Env         &_env;
		Allocator   &_alloc;
		Sculpt::Vfs &_vfs;

		Version const _version;

		Wifi        _wifi        { _alloc, _vfs, *this };
		Mobile_data _mobile_data { _env, _alloc, _vfs, *this };
		Screen      _screen      { _alloc, _vfs, *this };
		Gnss        _gnss        { _alloc, _vfs, *this };

		Requests _requests { _env, _alloc, *this, "settings_answer" };

		void _handle_request(Node const &node) { _requests.handle(node); }

		Sculpt::Vfs::Handler<Settings> _request_handler {
			_vfs, request_path, *this, &Settings::_handle_request };

		void _handle(Node const &) { _update(); }

		Sculpt::Vfs::Handler<Settings> _manager_handler {
			_vfs, "/model/manager", *this, &Settings::_handle };

		Sculpt::Vfs::Handler<Settings> _storage_handler {
			_vfs, "/report/chacheli/storage", *this, &Settings::_handle };

		Expanding_reporter _reporter { _env, "settings", "settings" };

		char   _buf [32*1024] { };
		char   _last[sizeof(_buf)] { };
		size_t _last_size = 0;

		void _update()
		{
			Value model { }, storage { "ram" };
			_manager_handler.with_node([&] (Node const &manager) {
				model = manager.attribute_value("model", model); });
			_storage_handler.with_node([&] (Node const &report) {
				storage = report.attribute_value("used", storage); });

			Generator::Result const result =
				Generator::generate({ _buf, sizeof(_buf) }, "settings", [&] (Generator &g) {
					g.attribute("version", _version);
					if (model.valid())
						g.attribute("model", model);
					g.attribute("storage", storage);
					_wifi.gen_status(g);
					_mobile_data.gen_status(g);
					_screen.gen_status(g);
					_gnss.gen_status(g); });

			result.with_result(
				[&] (size_t num_bytes) {
					if (num_bytes == _last_size && !memcmp(_buf, _last, num_bytes))
						return;
					memcpy(_last, _buf, num_bytes);
					_last_size = num_bytes;

					Node const node { Span(_last, _last_size) };
					_reporter.generate([&] (Generator &g) {
						g.node_attributes(node);
						g.append_node_content(node); }); },
				[&] (Buffer_error) { warning("settings: report exceeds its buffer"); });
		}

	public:

		Settings(Env &env, Allocator &alloc, Sculpt::Vfs &vfs, Version const &version)
		:
			_env(env), _alloc(alloc), _vfs(vfs), _version(version)
		{
			/* a request of before a restart is not performed again */
			try {
				File_content const content { _alloc, _vfs._root, request_path,
				                             File_content::Limit { 4096 } };
				content.node([&] (Node const &node) { _requests.ignore(node); });
			}
			catch (...) { }

			_update();
		}

		/**
		 * Perform a WiFi, mobile-data, screen, or GNSS request, false if
		 * 'request' is none
		 *
		 * Also for the requests of lf.
		 */
		bool perform_setting(Request const &request, Answer &answer)
		{
			return _wifi.perform(request, answer)
			    || _mobile_data.perform(request, answer)
			    || _screen.perform(request, answer)
			    || _gnss.perform(request, answer);
		}

		/**
		 * Action interface, the requests of the app
		 */
		Answer perform(Request const &request, Node const &) override
		{
			Answer answer { State::FAILED, { "not allowed: ", request.action } };
			perform_setting(request, answer);
			return answer;
		}

		/**
		 * Wifi::Observer interface
		 */
		void wifi_changed() override { _update(); }

		/**
		 * Mobile_data::Observer interface
		 */
		void mobile_changed() override { _update(); }

		/**
		 * Screen::Observer interface
		 */
		void screen_changed() override { _update(); }

		/**
		 * Gnss::Observer interface
		 */
		void gnss_changed() override { _update(); }
};

#endif /* _SETTINGS_H_ */
