/*
 * \brief  The settings of the system
 * \author Ivan Loskutov
 * \date   2026-12-03
 *
 * The requests of WiFi ('wifi.h').
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _SETTINGS_H_
#define _SETTINGS_H_

/* local includes */
#include <wifi.h>

namespace Chacheli { class Settings; }


class Chacheli::Settings
{
	private:

		using Answer = Request::Answer;

		Allocator   &_alloc;
		Sculpt::Vfs &_vfs;

		Wifi _wifi { _alloc, _vfs };

	public:

		Settings(Env &, Allocator &alloc, Sculpt::Vfs &vfs)
		:
			_alloc(alloc), _vfs(vfs)
		{ }

		/**
		 * Perform a WiFi request, false if 'request' is none
		 */
		bool perform_setting(Request const &request, Answer &answer)
		{
			return _wifi.perform(request, answer);
		}
};

#endif /* _SETTINGS_H_ */
