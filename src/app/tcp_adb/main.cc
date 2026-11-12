/*
 * \brief  adb over TCP: the device side of the PC's 'adb connect'
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * The TCP transport of the adb engine (src/lib/adb_engine/engine.h:
 * logcat, sync, a shell child per shell stream). It listens on the
 * config's 'port' and serves one connection at a time, a new connection
 * replaces the old one. A reader thread blocks in select, accept and recv,
 * reassembles the host's messages (Adb::Framer) and hands them to the
 * entrypoint through the inbox; the entrypoint feeds them to the engine
 * and sends the engine's messages (blocking socket, header and payload in
 * one write). The end of the stream, a receive error or a bad header ends
 * the connection. Config: the engine's attributes 'name', 'model',
 * 'device', 'auth', its <shell> template and <auth> node (the trusted
 * keys), 'port' (5555), libc's <vfs> and <libc> (sockets), and <files>
 * with the <vfs> that adb push/pull see.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <adb/framer.h>
#include <base/attached_rom_dataspace.h>
#include <base/blockade.h>
#include <base/heap.h>
#include <base/mutex.h>
#include <libc/component.h>
#include <usb_gadget/adb.h>
#include <util/reconstructible.h>

#include <engine.h>

/* libc includes */
#include <netinet/in.h>
#include <pthread.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Tcp_adb {

	using namespace Genode;

	using Header = Usb_gadget::Adb::Header;

	enum { HEADER_SIZE = Usb_gadget::Adb::HEADER_SIZE,
	       MAX_PAYLOAD = Usb_gadget::Adb::MAX_PAYLOAD };

	class Inbox;
	struct Tcp_transport;
	struct Main;
}


/*
 * What the reader thread hands to the entrypoint, in order
 */
class Tcp_adb::Inbox
{
	public:

		struct Item
		{
			enum Kind { CONNECTED, MESSAGE, DISCONNECTED };

			Kind   kind = MESSAGE;
			int    sd   = -1;    /* the connection the item belongs to */
			Header header { };
			char   payload[MAX_PAYLOAD];
		};

	private:

		enum { SLOTS = 8 };

		Item     _items[SLOTS];
		unsigned _head = 0, _count = 0;
		Mutex    _mutex { };
		Blockade _room  { };

		Signal_context_capability const _sigh;

	public:

		Inbox(Signal_context_capability sigh) : _sigh(sigh) { }

		/**
		 * Reader thread: fill the next free item, wait while there is none
		 */
		void put(auto const &fill_fn)
		{
			Item *item = nullptr;
			while (!item) {
				{
					Mutex::Guard guard(_mutex);
					if (_count < SLOTS)
						item = &_items[(_head + _count) % SLOTS];
				}
				if (!item) _room.block();
			}

			fill_fn(*item);

			{
				Mutex::Guard guard(_mutex);
				_count++;
			}
			Signal_transmitter(_sigh).submit();
		}

		/**
		 * Entrypoint: call 'fn(Item const &)' for every item, oldest first
		 */
		void take_all(auto const &fn)
		{
			for (;;) {
				Item const *item = nullptr;
				{
					Mutex::Guard guard(_mutex);
					if (_count) item = &_items[_head];
				}
				if (!item) return;

				fn(*item);

				{
					Mutex::Guard guard(_mutex);
					_head = (_head + 1) % SLOTS;
					_count--;
				}
				_room.wakeup();
			}
		}
};


/*
 * The engine's messages on the connection, sent by the entrypoint
 */
struct Tcp_adb::Tcp_transport : Adb::Transport
{
	int  sd     = -1;      /* the connection as the entrypoint sees it */
	bool failed = false;   /* a send failed, the reader ends it soon */

	char _buf[HEADER_SIZE + MAX_PAYLOAD];

	/* Main's inbox handler, which calls the engine's 'wakeup' after each round */
	Signal_context_capability wakeup_sigh { };

	/* Adb::Transport */
	bool ready() const override { return sd >= 0 && !failed; }

	void wakeup_soon() override { Signal_transmitter(wakeup_sigh).submit(); }

	void send(Header const &h, Const_byte_range_ptr const &payload) override
	{
		if (!ready() || h.data_length > MAX_PAYLOAD)
			return;

		Usb_gadget::Adb::write(h, (unsigned char *)_buf);
		if (h.data_length)
			Genode::memcpy(_buf + HEADER_SIZE, payload.start, h.data_length);

		Libc::with_libc([&] {
			char const *p   = _buf;
			size_t      len = HEADER_SIZE + h.data_length;
			while (len) {
				ssize_t const n = ::send(sd, p, len, 0);
				if (n <= 0) {
					warning("send failed, connection given up");
					failed = true;
					return;
				}
				p += n; len -= size_t(n);
			}
		});
	}
};


struct Tcp_adb::Main
{
	Libc::Env &_env;

	Attached_rom_dataspace _config { _env, "config" };

	Heap _heap { _env.ram(), _env.rm() };

	unsigned const _port = _config.node().attribute_value("port", 5555u);

	Signal_handler<Main> _inbox_handler { _env.ep(), *this, &Main::_handle_inbox };

	Inbox _inbox { _inbox_handler };

	Tcp_transport _transport { };

	Constructible<Adb::Engine> _engine { };

	void _handle_inbox()
	{
		using Item = Inbox::Item;

		_inbox.take_all([&] (Item const &item) {
			switch (item.kind) {
			case Item::CONNECTED:
				log("connection accepted");
				_transport.sd     = item.sd;
				_transport.failed = false;
				_engine->connected();
				break;
			case Item::MESSAGE:
				if (item.sd == _transport.sd)
					_engine->message(item.header,
					                 Const_byte_range_ptr(item.payload,
					                                      item.header.data_length));
				break;
			case Item::DISCONNECTED:
				if (item.sd == _transport.sd) {
					log("connection closed");
					_transport.sd = -1;
					_engine->disconnected();
				}
				Libc::with_libc([&] { ::close(item.sd); });
				break;
			}
		});

		_engine->wakeup();
	}

	/*
	 * Reader thread
	 */

	int         _listen_sd = -1;
	Adb::Framer _framer { };
	char        _recv_buf[16*1024];

	static int _listen(unsigned port)
	{
		int const sd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (sd < 0) {
			error("socket creation failed");
			return -1;
		}

		sockaddr_in addr { };
		addr.sin_family      = AF_INET;
		addr.sin_port        = htons((uint16_t)port);
		addr.sin_addr.s_addr = INADDR_ANY;

		if (::bind(sd, (sockaddr *)&addr, sizeof(addr))) {
			error("bind to port ", port, " failed");
			::close(sd);
			return -1;
		}
		if (::listen(sd, 1)) {
			error("listen failed");
			::close(sd);
			return -1;
		}
		return sd;
	}

	/* the connection is over, the entrypoint closes it */
	void _end(int &sd)
	{
		_inbox.put([&] (Inbox::Item &item) {
			item.kind = Inbox::Item::DISCONNECTED;
			item.sd   = sd; });
		sd = -1;
	}

	void _read_loop()
	{
		using Item = Inbox::Item;

		int sd = -1;

		for (;;) {
			fd_set rfds;
			FD_ZERO(&rfds);
			FD_SET(_listen_sd, &rfds);
			if (sd >= 0) FD_SET(sd, &rfds);

			if (::select(max(_listen_sd, sd) + 1, &rfds, nullptr, nullptr, nullptr) < 0)
				continue;

			/*
			 * A new connection replaces the old one, unless that one's
			 * host was let in: nobody can end its session by connecting.
			 * (The flag is the entrypoint's; a stale read costs one
			 * refused or one replaced connection.)
			 */
			if (FD_ISSET(_listen_sd, &rfds)) {
				int const new_sd = ::accept(_listen_sd, nullptr, nullptr);
				if (new_sd < 0)
					continue;
				if (sd >= 0 && _engine.constructed() && _engine->authorized()) {
					::close(new_sd);
					continue;
				}
				if (sd >= 0) _end(sd);
				sd = new_sd;
				_framer.reset();
				_inbox.put([&] (Item &item) {
					item.kind = Item::CONNECTED;
					item.sd   = sd; });
				continue;
			}

			if (sd < 0 || !FD_ISSET(sd, &rfds))
				continue;

			ssize_t const n = ::recv(sd, _recv_buf, sizeof(_recv_buf), 0);
			if (n <= 0) {
				_end(sd);
				continue;
			}

			_framer.feed(_recv_buf, size_t(n),
				[&] (Header const &h, char const *payload, size_t len) {
					_inbox.put([&] (Item &item) {
						item.kind   = Item::MESSAGE;
						item.sd     = sd;
						item.header = h;
						Genode::memcpy(item.payload, payload, len); }); });

			if (_framer.broken()) {
				warning("bad adb header, connection closed");
				_end(sd);
			}
		}
	}

	static void *_reader_entry(void *arg)
	{
		((Main *)arg)->_read_loop();
		return nullptr;
	}

	Main(Libc::Env &env) : _env(env)
	{
		Node const &config = _config.node();

		_transport.wakeup_sigh = _inbox_handler;

		auto const construct_engine = [&] (Node const &files_vfs) {
			_engine.construct(env, _heap, _transport, config, files_vfs, "tcp"); };

		config.with_sub_node("files",
			[&] (Node const &files) {
				files.with_sub_node("vfs", construct_engine,
				                    [&] { construct_engine(Node()); }); },
			[&] { construct_engine(Node()); });

		_listen_sd = _listen(_port);
		if (_listen_sd < 0)
			return;

		log("tcp_adb: listening on port ", _port);

		pthread_t reader;
		if (pthread_create(&reader, nullptr, _reader_entry, this))
			error("reader thread could not be started");
	}
};


void Libc::Component::construct(Libc::Env &env)
{
	/* the constructor opens the listening socket */
	Libc::with_libc([&] { static Tcp_adb::Main main(env); });
}
