/*
 * \brief  Terminal server that echoes, for the test of the VMM's ports
 * \author Ivan Loskutov
 * \date   2026-12-27
 *
 * A session starts with the line "session <n>", counted from 1, and then
 * returns what the client writes. The log tells when a session opens and
 * closes. Data the client does not read is kept, up to the buffer's size.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_ram_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <os/ring_buffer.h>
#include <root/component.h>
#include <terminal_session/terminal_session.h>

namespace Terminal_echo {
	using namespace Genode;
	struct Session_component;
	struct Root;
	struct Main;
}


struct Terminal_echo::Session_component
:
	Rpc_object<Terminal::Session, Session_component>
{
	unsigned const _number;

	Attached_ram_dataspace _io;

	Ring_buffer<char, 32*1024, Ring_buffer_unsynchronized> _data { };

	Signal_context_capability _read_avail { };

	size_t _put(char const *src, size_t n)
	{
		size_t i = 0;
		for (; i < n && _data.avail_capacity(); i++) _data.add(src[i]);
		if (i && _read_avail.valid()) Signal_transmitter(_read_avail).submit();
		return i;
	}

	Session_component(Env &env, unsigned number)
	:
		_number(number), _io(env.ram(), env.rm(), 4096)
	{
		log("session ", _number, " opened");
		String<32> const hello("session ", _number, "\n");
		_put(hello.string(), hello.length() - 1);
	}

	~Session_component() { log("session ", _number, " closed"); }

	size_t _read(size_t n)
	{
		size_t i = 0;
		for (; i < min(n, _io.size()) && !_data.empty(); i++)
			_io.local_addr<char>()[i] = _data.get();
		return i;
	}

	size_t _write(size_t n) { return _put(_io.local_addr<char>(), min(n, _io.size())); }

	Dataspace_capability _dataspace() { return _io.cap(); }

	Size size()  override { return { }; }
	bool avail() override { return !_data.empty(); }

	void read_avail_sigh(Signal_context_capability sigh) override
	{
		_read_avail = sigh;
		if (!_data.empty()) Signal_transmitter(sigh).submit();
	}

	void connected_sigh(Signal_context_capability sigh) override {
		Signal_transmitter(sigh).submit(); }

	void size_changed_sigh(Signal_context_capability) override { }

	size_t read (void *, size_t)       override { return 0; }
	size_t write(void const *, size_t) override { return 0; }
};


struct Terminal_echo::Root : Root_component<Session_component>
{
	Env &_env;

	unsigned _count = 0;

	Create_result _create_session(char const *) override {
		return *new (md_alloc()) Session_component(_env, ++_count); }

	Root(Env &env, Allocator &alloc)
	: Root_component<Session_component>(env.ep(), alloc), _env(env) { }
};


struct Terminal_echo::Main
{
	Env &_env;

	Sliced_heap _heap { _env.ram(), _env.rm() };

	Root _root { _env, _heap };

	Main(Env &env) : _env(env) { env.parent().announce(env.ep().manage(_root)); }
};


void Component::construct(Genode::Env &env) { static Terminal_echo::Main main(env); }
