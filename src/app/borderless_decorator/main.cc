/*
 * \brief  Decorator of 'wm' without decorations
 * \author Ivan Loskutov
 * \date   2026-11-12
 *
 * 'wm' places a window where its decorator puts the window's content view.
 * This decorator draws nothing: each window of the layouter's
 * "window_layout" gets a content view of exactly the window's geometry,
 * clipped to its target, stacked in the layout's order (the first window
 * of a target in front). Windows absent from the layout lose their view
 * and are hidden.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <base/registry.h>
#include <gui_session/connection.h>

namespace Borderless_decorator {

	using namespace Genode;

	using Rect = Gui::Rect;

	struct Content_view;
	struct Main;
}


struct Borderless_decorator::Content_view : Noncopyable
{
	using Command = Gui::Session::Command;

	Gui::Connection &_gui;

	Registry<Content_view>::Element _element;

	Gui::View_ref          _view_ref { };
	Gui::View_ids::Element _id { _view_ref, _gui.view_ids };

	unsigned const win_id;

	bool present = true;   /* in the most recent layout */

	Content_view(Gui::Connection &gui, Registry<Content_view> &registry,
	             unsigned win_id)
	:
		_gui(gui), _element(registry, *this), win_id(win_id)
	{
		/* the window ID as title makes the view the window's content */
		_gui.view(_id.id(), { .title = { win_id }, .rect = { }, .front = false });
	}

	~Content_view() { _gui.destroy_view(_id.id()); }

	void place(Rect clip, Rect rect)
	{
		Rect const visible = Rect::intersect(clip, rect);
		_gui.enqueue<Command::Geometry>(_id.id(), visible);
		_gui.enqueue<Command::Offset>(_id.id(), rect.at - visible.at);
	}

	void front() { _gui.enqueue<Command::Front>(_id.id()); }
};


struct Borderless_decorator::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Gui::Connection _gui { _env };

	Attached_rom_dataspace _layout { _env, "window_layout" };

	Registry<Content_view> _views { };

	Signal_handler<Main> _layout_handler {
		_env.ep(), *this, &Main::_handle_layout };

	Content_view &_view(unsigned win_id)
	{
		Content_view *found = nullptr;
		_views.for_each([&] (Content_view &view) {
			if (view.win_id == win_id) found = &view; });

		return found ? *found : *new (_heap) Content_view(_gui, _views, win_id);
	}

	void _handle_layout()
	{
		_layout.update();

		_views.for_each([&] (Content_view &view) { view.present = false; });

		/* front-most window first, as the layouter lists them */
		static constexpr unsigned MAX_WINDOWS = 64;
		Content_view *order[MAX_WINDOWS];
		unsigned count = 0;

		_layout.node().for_each_sub_node("boundary", [&] (Node const &boundary) {
			Rect const clip = Rect::from_node(boundary);
			boundary.for_each_sub_node("window", [&] (Node const &window) {
				unsigned const id = window.attribute_value("id", 0u);
				if (!id || count == MAX_WINDOWS)
					return;
				Content_view &view = _view(id);
				view.present = true;
				view.place(clip, Rect::from_node(window));
				order[count++] = &view;
			});
		});

		/* back-most first, so each 'front' ends in front of the ones before */
		while (count)
			order[--count]->front();

		_views.for_each([&] (Content_view &view) {
			if (!view.present) destroy(_heap, &view); });

		_gui.execute();
	}

	Main(Env &env) : _env(env)
	{
		_layout.sigh(_layout_handler);
		_handle_layout();
	}
};


void Component::construct(Genode::Env &env)
{
	static Borderless_decorator::Main main(env);
}
