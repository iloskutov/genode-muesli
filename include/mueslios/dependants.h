/*
 * \brief  The children of a deploy config that rely on a child
 * \author Ivan Loskutov
 * \date   2026-10-25
 *
 * A child of the deploy config (/model/deploy) relies on the child 'c' if
 * its 'connect' routes a session to 'c', directly ('+ child c') or through
 * an alias of the deploy to it ('+ alias a | child: c', '+ child a').
 * Aliases of option files are not looked at. The rule of Chacheli's
 * uninstall and of 'lf components remove'.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__MUESLIOS__DEPENDANTS_H_
#define _INCLUDE__MUESLIOS__DEPENDANTS_H_

/* Genode includes */
#include <base/node.h>

namespace Mueslios {

	/**
	 * True if 'server' is 'child' or an alias of the deploy to it
	 */
	template <typename NAME>
	static inline bool server_is(Genode::Node const &deploy, NAME const &server,
	                             NAME const &child)
	{
		if (server == child)
			return true;

		bool alias = false;
		deploy.for_each_sub_node("alias", [&] (Genode::Node const &node) {
			if (node.attribute_value("name",  NAME()) == server
			 && node.attribute_value("child", NAME()) == child)
				alias = true; });
		return alias;
	}

	/**
	 * Call 'fn' with the name of each other child of the deploy that
	 * routes a session to 'child'
	 */
	template <typename NAME, typename FN>
	static inline void for_each_dependant(Genode::Node const &deploy,
	                                      NAME const &child, FN const &fn)
	{
		deploy.for_each_sub_node("child", [&] (Genode::Node const &node) {
			NAME const name = node.attribute_value("name", NAME());
			if (name == child)
				return;

			bool uses = false;
			node.with_optional_sub_node("connect", [&] (Genode::Node const &connect) {
				connect.for_each_sub_node([&] (Genode::Node const &session) {
					session.with_optional_sub_node("child", [&] (Genode::Node const &target) {
						if (server_is(deploy, target.attribute_value("name", NAME()), child))
							uses = true; }); }); });
			if (uses)
				fn(name);
		});
	}
}

#endif /* _INCLUDE__MUESLIOS__DEPENDANTS_H_ */
