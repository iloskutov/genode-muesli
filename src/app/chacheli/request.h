/*
 * \brief  Requests to Chacheli and its answers
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Löffeli writes one request at a time to /model/request:
 *
 *   request | id: 17 | action: ping
 *
 * Chacheli answers in its report 'request' (/report/chacheli/request):
 *
 *   request | id: 17 | action: ping | state: done | message: pong
 *   + request | id: 16 | action: frob | state: failed | message: unknown action: frob
 *
 * An answer repeats the request's 'action' and, if given, 'partition',
 * 'user' and 'pkg' ('Request::Echo'): a client takes an answer only if
 * they match its request as well as the id (loeffeli/request.h). A
 * request with an attribute longer than its member of 'Request' (e.g. a
 * 'pkg' of 100 bytes or more) fails with '<attribute> too long', so that
 * an attribute of a payload ('pkg' of 'prepare', which the echo leaves to
 * the payload) is always the request's value, not a cut one.
 *
 * The top-level node is the answer changed last, the sub nodes are the
 * answers before it (newest first), so a client finds its answer even if
 * another request followed. The answer of a running request always stays
 * in the report. 'state' is 'running', 'done' or 'failed'. A request that
 * arrives while another one runs fails with 'chacheli busy', the running
 * one goes on and its final state moves to the top. 'ping' is answered
 * 'pong' at any time, also while a request runs. A failed answer is also
 * logged (a warning with the action, the partition and the message).
 *
 * A request may carry sub nodes (the routes of 'deploy', 'install.h'). An
 * answer may carry a payload, attributes and sub nodes after 'message'
 * (the answer to 'prepare'): the payload of the latest such answer is kept
 * and generated with it, also as '+ request' sub node.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _REQUEST_H_
#define _REQUEST_H_

/* Genode includes */
#include <base/log.h>
#include <base/node.h>
#include <os/reporter.h>

namespace Chacheli {

	using namespace Genode;

	struct Request;
	struct Action;
	class  Requests;
}


struct Chacheli::Request
{
	using Id        = unsigned long;
	using Action    = String<32>;
	using Partition = String<64>;
	using User      = String<64>;
	using Pkg       = String<100>;  /* 'Depot::Archive::Path' */
	using Name      = String<64>;
	using Value     = String<32>;
	using Message   = String<128>;
	using Ssid      = String<128>;  /* encoded, as in the driver's config */
	using Secret    = String<64>;   /* a WPA passphrase has 8 to 63 */

	enum class State { RUNNING, DONE, FAILED };

	Id        id;
	Action    action;
	Partition partition;
	User      user;
	Pkg       pkg;
	Name      name;
	Value     ram, caps, priority;
	bool      keep, force, replace;
	Ssid      ssid;
	Secret    passphrase;
	Value     seconds;

	static Request from_node(Node const &node)
	{
		return { .id        = node.attribute_value("id", Id(0)),
		         .action    = node.attribute_value("action", Action()),
		         .partition = node.attribute_value("partition", Partition()),
		         .user      = node.attribute_value("user", User()),
		         .pkg       = node.attribute_value("pkg", Pkg()),
		         .name      = node.attribute_value("name", Name()),
		         .ram       = node.attribute_value("ram", Value()),
		         .caps      = node.attribute_value("caps", Value()),
		         .priority  = node.attribute_value("priority", Value()),
		         .keep      = node.attribute_value("keep", false),
		         .force     = node.attribute_value("force", false),
		         .replace   = node.attribute_value("replace", false),
		         .ssid      = node.attribute_value("ssid", Ssid()),
		         .passphrase = node.attribute_value("passphrase", Secret()),
		         .seconds   = node.attribute_value("seconds", Value()) };
	}

	/**
	 * Name of the first attribute of 'node' that does not fit into its
	 * member above, nullptr if all fit
	 *
	 * A request with such an attribute is refused: a cut value would name
	 * another pkg, and a payload attribute taken from it (the 'pkg' of a
	 * 'prepare' answer) would not equal the request's.
	 */
	static char const *too_long(Node const &node)
	{
		struct { char const *name; size_t capacity; } const attrs[] {
			{ "action",    Action::capacity()    },
			{ "partition", Partition::capacity() },
			{ "user",      User::capacity()      },
			{ "pkg",       Pkg::capacity()       },
			{ "name",      Name::capacity()      },
			{ "ram",       Value::capacity()     },
			{ "caps",      Value::capacity()     },
			{ "priority",  Value::capacity()     },
			{ "ssid",      Ssid::capacity()      },
			{ "passphrase", Secret::capacity()   },
			{ "seconds",   Value::capacity()     } };

		for (auto const &attr : attrs)
			if (node.attribute_value(attr.name, String<256>()).length() > attr.capacity)
				return attr.name;
		return nullptr;
	}

	struct Answer
	{
		State   state;
		Message message;
	};

	/**
	 * Attributes of the request that its answer repeats, as written
	 * (not cut to the sizes above)
	 */
	struct Echo
	{
		using Value = String<256>;

		Value action, partition, user, pkg;

		static Echo from_node(Node const &node)
		{
			return { .action    = node.attribute_value("action",    Value()),
			         .partition = node.attribute_value("partition", Value()),
			         .user      = node.attribute_value("user",      Value()),
			         .pkg       = node.attribute_value("pkg",       Value()) };
		}

		/**
		 * Generate the attributes, those of 'payload' excepted
		 */
		void generate(Generator &g, Node const *payload) const
		{
			auto attr = [&] (char const *name, Value const &value) {
				if (value.valid() && !(payload && payload->has_attribute(name)))
					g.attribute(name, value); };

			attr("action",    action);
			attr("partition", partition);
			attr("user",      user);
			attr("pkg",       pkg);
		}
	};
};


/**
 * Performer of the actions
 */
struct Chacheli::Action : Interface
{
	/**
	 * Perform 'request'
	 *
	 * Must return at once (within milliseconds): a client counts a
	 * request that another client overwrote as lost when it has no answer
	 * for 2 s (loeffeli/request.h). An action that does not end at once
	 * answers 'RUNNING' and calls 'Requests::finish' when it ends.
	 *
	 * \param node  the request as written, with its sub nodes
	 */
	virtual Request::Answer perform(Request const &request, Node const &node) = 0;
};


class Chacheli::Requests : Noncopyable
{
	private:

		using Id      = Request::Id;
		using State   = Request::State;
		using Message = Request::Message;
		using Answer  = Request::Answer;
		using Echo    = Request::Echo;

		struct Entry
		{
			Id      id;
			Echo    echo;
			State   state;
			Message message;
		};

		static constexpr unsigned MAX_ENTRIES = 8;

		Entry    _entries[MAX_ENTRIES] { };  /* [0] changed last */
		unsigned _count = 0;

		Id   _running = 0;  /* id of the running request, 0 if none */
		Echo _running_echo { };
		Id   _ignored = 0;  /* id of the request found at the start */

		Action &_action;

		Allocator &_alloc;

		/* payload of the answer for '_payload_id' */
		Constructible<Buffered_node> _payload { };
		Id _payload_id = 0;

		Expanding_reporter _reporter;

		static char const *_state_name(State state)
		{
			switch (state) {
			case State::RUNNING: return "running";
			case State::DONE:    return "done";
			case State::FAILED:  return "failed";
			}
			return "";
		}

		bool _known(Id id) const
		{
			for (unsigned i = 0; i < _count; i++)
				if (_entries[i].id == id)
					return true;
			return false;
		}

		/**
		 * Return the slot for the answer of 'id'
		 *
		 * Its own, else a free one, else the oldest that is not the
		 * running request's.
		 */
		unsigned _slot(Id id)
		{
			for (unsigned i = 0; i < _count; i++)
				if (_entries[i].id == id)
					return i;

			if (_count < MAX_ENTRIES)
				return _count++;

			unsigned i = _count - 1;
			while (i > 0 && _entries[i].id == _running)
				i--;
			return i;
		}

		/**
		 * Put the answer for 'id' to the top
		 */
		void _answer(Id id, Echo const &echo, Answer const &answer)
		{
			if (answer.state == State::FAILED)
				warning("request '", echo.action, "'",
				        echo.partition.valid() ? " of " : "", echo.partition,
				        " failed: ", answer.message);

			for (unsigned i = _slot(id); i > 0; i--)
				_entries[i] = _entries[i - 1];

			_entries[0] = { id, echo, answer.state, answer.message };

			_reporter.generate([&] (Generator &g) {
				for (unsigned i = 0; i < _count; i++) {
					Entry const &e = _entries[i];
					bool const payload = e.id == _payload_id && _payload.constructed();
					auto attributes = [&] {
						g.attribute("id", e.id);
						e.echo.generate(g, payload ? &*_payload : nullptr);
						g.attribute("state", _state_name(e.state));
						if (e.message.valid())
							g.attribute("message", e.message);
						if (payload) {
							g.node_attributes(*_payload);
							g.append_node_content(*_payload);
						}
					};
					if (i == 0) attributes();
					else        g.node("request", attributes);
				}
			});
		}

	public:

		/**
		 * Constructor
		 *
		 * \param report  label of the report of the answers
		 */
		Requests(Env &env, Allocator &alloc, Action &action,
		         char const *report = "request")
		:
			_action(action), _alloc(alloc), _reporter(env, "request", report)
		{ }

		/**
		 * Remember the request found at the start without performing it
		 *
		 * It was written before a restart of Chacheli and may have been
		 * performed already.
		 */
		void ignore(Node const &node)
		{
			_ignored = Request::from_node(node).id;
		}

		/**
		 * Handle a new content of /model/request
		 */
		void handle(Node const &node)
		{
			if (!node.has_type("request"))
				return;

			Request const request = Request::from_node(node);
			Echo    const echo    = Echo::from_node(node);

			/* the same request seen again, or no request */
			if (request.id == 0 || request.id == _ignored || _known(request.id))
				return;

			/* liveness, also while a request runs */
			if (request.action == "ping") {
				_answer(request.id, echo, { State::DONE, "pong" });
				return;
			}

			if (_running) {
				_answer(request.id, echo, { State::FAILED, "chacheli busy" });
				return;
			}

			if (char const * const attr = Request::too_long(node)) {
				_answer(request.id, echo, { State::FAILED, { attr, " too long" } });
				return;
			}

			Answer const answer = _action.perform(request, node);
			if (answer.state == State::RUNNING) {
				_running      = request.id;
				_running_echo = echo;
			}

			_answer(request.id, echo, answer);
		}

		/**
		 * Report the final state of the running request
		 */
		void finish(Answer const &answer)
		{
			if (!_running)
				return;

			Id const id = _running;
			_running = 0;
			_answer(id, _running_echo, answer);
		}

		/**
		 * Report the final state of the running request with a payload
		 *
		 * \param payload  its attributes and sub nodes follow 'message'
		 */
		void finish(Answer const &answer, Node const &payload)
		{
			if (!_running)
				return;

			_payload.construct(_alloc, payload);
			_payload_id = _running;
			finish(answer);
		}

		bool running() const { return _running != 0; }
};

#endif /* _REQUEST_H_ */
