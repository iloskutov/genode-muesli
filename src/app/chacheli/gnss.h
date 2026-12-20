/*
 * \brief  GNSS (location) on and off, for lf and the Settings app
 * \date   2026-12-14
 *
 * GNSS is its own option /model/option/gnss: the receiver's driver and the
 * state directory of the phone's daemons, all 'enabled: no' in the image
 * (not in the board option, as WiFi). The daemons that compute the fixes
 * are part of the pkg location (the position service of the apps),
 * installed as the child 'location' of the deploy (lf depot install). The
 * requests
 *
 *   gnss_on   set 'enabled' of every child of the option and of the
 *             deploy's child location, and add the option to
 *             /model/deploy if a deploy saved before the image had GNSS
 *             lacks it
 *   gnss_off  clear it: depot_deploy stops the children
 *
 * edit the model as Sculpt's manager does; 'lf configs save' keeps the
 * choice. The state comes from the channel 'gnss_state' of the daemons
 * (/report/channel/gnss_state), which the location app shows as well, and
 * what the location service uses for its clients from its channel
 * 'location_state'. The status is part of the report "settings":
 *
 *   + gnss | enabled: yes | use: gnss | clients: 1 | active: yes | fix: 3d | used: 8 | visible: 12
 *
 * 'enabled' is "missing" if the image has no such option. 'use' is none
 * without a client of the location service, cell while its clients get
 * positions from the cells, gnss while one asks for GNSS. 'active' tells
 * that the receiver runs: the daemons run it only while a client asks for
 * GNSS.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _GNSS_H_
#define _GNSS_H_

/* sculpt_manager includes */
#include <vfs.h>

/* local includes */
#include <request.h>

namespace Chacheli { class Gnss; }


class Chacheli::Gnss : Noncopyable
{
	public:

		using Answer = Request::Answer;
		using State  = Request::State;

		struct Observer : Interface { virtual void gnss_changed() = 0; };

		static constexpr char const *option_path = "/model/option/gnss";
		static constexpr char const *state_path  = "/report/channel/gnss_state";
		static constexpr char const *use_path    = "/report/channel/location_state";
		static constexpr char const *deploy_path = "/model/deploy";
		static constexpr char const *stack_name  = "location";

		enum class Enabled { MISSING, NO, PARTLY, YES };

	private:

		using Name  = String<32>;
		using Value = String<16>;

		Allocator   &_alloc;
		Sculpt::Vfs &_vfs;
		Observer    &_observer;

		void _with_option(auto const &fn)
		{
			try {
				File_content const content { _alloc, _vfs._root, option_path,
				                             File_content::Limit { 64*1024 } };
				content.node([&] (Node const &node) { fn(node); });
			}
			catch (...) { }
		}

		void _with_deploy(auto const &fn)
		{
			try {
				File_content const content { _alloc, _vfs._root, deploy_path,
				                             File_content::Limit { 256*1024 } };
				content.node([&] (Node const &node) { fn(node); });
			}
			catch (...) { }
		}

		/**
		 * Call 'fn' with the deploy's child location if installed
		 */
		void _with_stack(auto const &fn)
		{
			_with_deploy([&] (Node const &deploy) {
				deploy.for_each_sub_node("child", [&] (Node const &child) {
					if (child.attribute_value("name", Name()) == stack_name)
						fn(child); }); });
		}

		void _handle(Node const &) { _observer.gnss_changed(); }

		Sculpt::Vfs::Handler<Gnss> _option_handler {
			_vfs, option_path, *this, &Gnss::_handle };

		Sculpt::Vfs::Handler<Gnss> _state_handler {
			_vfs, state_path, *this, &Gnss::_handle };

		Sculpt::Vfs::Handler<Gnss> _use_handler {
			_vfs, use_path, *this, &Gnss::_handle };

		Answer _switch(bool on)
		{
			Name     names[16] { };
			unsigned count = 0;
			_with_option([&] (Node const &option) {
				option.for_each_sub_node("child", [&] (Node const &child) {
					if (count < 16)
						names[count++] = child.attribute_value("name", Name()); }); });

			if (!count)
				return { State::FAILED, { "no GNSS (no children in ", option_path, ")" } };

			bool deployed = false, stack = false;
			_with_deploy([&] (Node const &deploy) {
				deploy.for_each_sub_node("option", [&] (Node const &option) {
					if (option.attribute_value("name", Name()) == "gnss")
						deployed = true; }); });
			_with_stack([&] (Node const &) { stack = true; });

			if ((on && !deployed) || stack)
				_vfs.edit(deploy_path, [&] (Hid_edit &edit) {
					if (on && !deployed)
						edit.append("deploy", [&] (Generator &g) {
							g.node("option", [&] { g.attribute("name", "gnss"); }); });
					if (stack)
						edit.adjust({ "deploy | + child ", stack_name, " | : enabled" }, Value(),
							[&] (Value const &) { return on ? "yes" : "no"; }); });

			_vfs.edit(option_path, [&] (Hid_edit &edit) {
				for (unsigned i = 0; i < count; i++)
					edit.adjust({ "option | + child ", names[i], " | : enabled" }, Value(),
						[&] (Value const &) { return on ? "yes" : "no"; }); });

			return { State::DONE, { "gnss ", on ? "on" : "off" } };
		}

	public:

		Gnss(Allocator &alloc, Sculpt::Vfs &vfs, Observer &observer)
		: _alloc(alloc), _vfs(vfs), _observer(observer) { }

		Enabled enabled()
		{
			unsigned yes = 0, all = 0;
			auto count = [&] (Node const &child) {
				all++;
				if (child.attribute_value("enabled", true)) yes++; };
			_with_option([&] (Node const &option) {
				option.for_each_sub_node("child", count); });
			if (all)
				_with_stack(count);

			return !all ? Enabled::MISSING : !yes ? Enabled::NO
			     : yes < all ? Enabled::PARTLY : Enabled::YES;
		}

		/**
		 * Perform a request of GNSS, false if 'request' is none
		 */
		bool perform(Request const &request, Answer &answer)
		{
			if      (request.action == "gnss_on")  answer = _switch(true);
			else if (request.action == "gnss_off") answer = _switch(false);
			else return false;
			return true;
		}

		void gen_status(Generator &g)
		{
			Enabled const e = enabled();
			g.node("gnss", [&] {
				g.attribute("enabled", e == Enabled::MISSING ? "missing"
				                     : e == Enabled::NO      ? "no"
				                     : e == Enabled::PARTLY  ? "partly" : "yes");
				if (e == Enabled::NO || e == Enabled::MISSING)
					return;
				Value    use     { "none" };
				unsigned clients = 0;
				_use_handler.with_node([&] (Node const &state) {
					use     = state.attribute_value("use", use);
					clients = state.attribute_value("clients", 0u); });
				g.attribute("use",     use);
				g.attribute("clients", clients);
				_state_handler.with_node([&] (Node const &state) {
					g.attribute("active",  state.attribute_value("active", false));
					g.attribute("fix",     state.attribute_value("fix", Value("none")));
					g.attribute("used",    state.attribute_value("used",    0u));
					g.attribute("visible", state.attribute_value("visible", 0u)); });
			});
		}
};

#endif /* _GNSS_H_ */
