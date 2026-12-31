/*
 * \brief  The routes of an install, chosen by rules
 * \author Ivan Loskutov
 * \date   2026-11-15
 *
 * 'lf depot install' takes a route for each requirement of a pkg that has
 * no '--route' flag from these rules, over the candidates Chacheli answered to
 * 'prepare' ('<server>' or '<server>:<name>', 'parent' for the parent):
 *
 *   <type>:<name>          the one candidate that provides a service of
 *                          the type with that name ('gui:focus' ->
 *                          'gui:focus')
 *   gui of a UI app        the shell: the one candidate of another server
 *                          than 'gui' that provides an unnamed 'gui'
 *   gui, gui:<name>        the GUI server 'gui'
 *   event                  the GUI server 'gui'
 *   rom:catalog            'model', the catalog of the UI apps
 *   rom:<name>             'report', a channel of the system's report
 *                          server ('call_state', 'network_state', ...:
 *                          a pkg reports it as 'report:<name>', chacheli/
 *                          install.h), so that no pkg depends on another
 *                          one or on a driver
 *   report, report:<name>  'report', the reports of the system, a named
 *                          one as a channel
 *   fs:modem_img           'modem_fw', the modem's firmware partition
 *                          (option modem)
 *   fs:gnss_fs             'gnss_fs', the state directory of the GNSS
 *                          daemons (option gnss)
 *   fs, fs:<name>          'default_fs_rw', the file system in use
 *   android_chardev:gnss   'bcm47765_gnss', the GNSS receiver (option gnss)
 *   android_chardev:aoc    'pixel_aoc', the AoC with the sensors (option aoc)
 *   android_chardev        'pixel_modem', the modem's link (option modem)
 *   android_binder         'sensor_stack', Android's ISensorManager of the
 *                          pkg of that name (for gpsd of location)
 *   terminal:sensors       'sensor_stack', the phone's sensors as a stream
 *                          (for the guest of a VMM)
 *   rtc                    'rtc', the RTC driver (on the Pixel the
 *                          platform driver provides an Rtc as well)
 *   gpu                    'panthor_gpu', the GPU driver (option board of
 *                          the Pixel): the GPU of a Mesa app and of the
 *                          Mesa pkg 'mesa26_gpu-panfrost'; the app's driver
 *                          ROM follows its gpu (chacheli/install.h), on the
 *                          CPU with '--route gpu=mesa26_gpu-softpipe'
 *   vdec                   'exynos_mfc', the video decoder (option vdec)
 *   play                   'audio_mixer', the loudspeakers (option audio)
 *   vm                     'parent', the virtualization of core (for a
 *                          VMM)
 *   nic                    'network', the NIC router of the base image
 *
 * A rule whose candidate is not there leaves the requirement to the
 * single candidate, a question on a terminal, or a refusal.
 *
 * The servers 'gui', 'model', 'report', 'default_fs_rw', 'network' and
 * 'rtc' are those of the base image (options muesli, muesli_gui, managed,
 * board), 'modem_fw' and 'pixel_modem' those of the option modem,
 * 'gnss_fs' and 'bcm47765_gnss' those of the option gnss, 'pixel_aoc'
 * that of the option aoc, 'exynos_mfc' that of the option vdec,
 * 'audio_mixer' that of the option audio, 'sensor_stack' a pkg.
 *
 * A route of the types below gives a pkg access to input, the screen's
 * content, or hardware: chosen by a rule, it is a permission that the
 * user grants ('permission').
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _AUTOROUTE_H_
#define _AUTOROUTE_H_

/* Genode includes */
#include <util/string.h>

namespace Loeffeli::Autoroute {

	using Id = Genode::String<100>;

	/**
	 * Server of a candidate id, 'gui' of 'gui:focus'
	 */
	static inline Id server(Id const &candidate)
	{
		char const * const s = candidate.string();
		char const * const colon = strchr(s, ':');
		return colon ? Id(Genode::Cstring(s, size_t(colon - s))) : candidate;
	}

	/**
	 * Name of a candidate's service, empty if unnamed
	 */
	static inline Id name(Id const &candidate)
	{
		char const * const colon = strchr(candidate.string(), ':');
		return colon ? Id(colon + 1) : Id();
	}

	/**
	 * Index of the candidate the rules choose, -1 if they choose none
	 *
	 * \param type        the requirement's service type ('rom', 'gui', ...)
	 * \param label       its name ('call_state'), empty if unnamed
	 * \param candidates  'count' candidate ids
	 * \param app         the pkg is a UI app (it has an 'app' file)
	 */
	template <typename CANDIDATES>
	static int choose(Id const &type, Id const &label, CANDIDATES const &candidates,
	                  unsigned count, bool app)
	{
		auto find = [&] (auto const &match) {
			int found = -1;
			for (unsigned i = 0; i < count; i++)
				if (match(candidates[i].id)) {
					if (found >= 0) return -1;   /* not the one */
					found = int(i);
				}
			return found; };

		auto server_is = [&] (char const *s) {
			return find([&] (Id const &c) { return c == s; }); };

		/* a channel: a service of this name */
		if (label.length() > 1) {
			int const channel = find([&] (Id const &c) { return name(c) == label; });
			if (channel >= 0)
				return channel;
		}

		if (type == "gui") {
			if (app && label.length() <= 1) {
				int const shell = find([&] (Id const &c) {
					return name(c).length() <= 1 && server(c) != "gui"
					                              && server(c) != "parent"; });
				if (shell >= 0)
					return shell;
			}
			return server_is("gui");
		}

		if (type == "event")                       return server_is("gui");
		if (type == "rom" && label == "catalog")   return server_is("model");
		if (type == "rom" && label.length() > 1)   return server_is("report");
		if (type == "report")                      return server_is("report");
		if (type == "fs" && label == "modem_img")  return server_is("modem_fw");
		if (type == "fs" && label == "gnss_fs")    return server_is("gnss_fs");
		if (type == "fs")                          return server_is("default_fs_rw");
		if (type == "android_chardev" && label == "gnss")
		                                           return server_is("bcm47765_gnss");
		if (type == "android_chardev" && label == "aoc")
		                                           return server_is("pixel_aoc");
		if (type == "android_chardev")             return server_is("pixel_modem");
		if (type == "android_binder")              return server_is("sensor_stack");
		if (type == "terminal" && label == "sensors")
		                                           return server_is("sensor_stack");
		if (type == "rtc")                         return server_is("rtc");

		if (type == "gpu")                         return server_is("panthor_gpu");
		if (type == "vdec")                        return server_is("exynos_mfc");
		if (type == "play")                        return server_is("audio_mixer");
		if (type == "vm")                          return server_is("parent");
		if (type == "nic")                         return server_is("network");

		return -1;
	}

	/**
	 * Whether a route of 'type' with 'label' is a permission
	 *
	 * Besides the types below, the channels of Chacheli's settings
	 * (chacheli/settings.h).
	 */
	static inline bool permission(Id const &type, Id const &label)
	{
		static char const * const settings_channels[] = {
			"settings", "settings_answer", "settings_request" };

		if (type == "rom" || type == "report")
			for (char const *c : settings_channels)
				if (label == c)
					return true;

		static char const * const types[] = {
			"event", "capture", "platform", "dma", "io_mem", "io_port", "irq",
			"trace", "vm", "usb", "usb_host", "block", "pin_state",
			"pin_control", "i2c", "android_chardev" };

		for (char const *t : types)
			if (type == t)
				return true;
		return false;
	}
}

#endif /* _AUTOROUTE_H_ */
