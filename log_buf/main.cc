/*
 * LOG server that buffers recent output and publishes it as a Report/ROM.
 *
 * Pattern: terminal_log (Rpc_object<Log_session> + Root_component).
 * Buffer:  shared ring, keeps last BUF_CAP bytes; memmove-on-overflow.
 * Report:  Expanding_reporter publishes <log>...sanitized text...</log>.
 * Reader:  rom.xml().decoded_content<String<N>>()
 *
 * ANSI CSI escape sequences (ESC '[' params final) are stripped on write so
 * the buffer contains only printable characters and newlines.
 */

#include <base/component.h>
#include <base/heap.h>
#include <root/component.h>
#include <log_session/log_session.h>
#include <os/reporter.h>
#include <util/string.h>

namespace Log_buf {
	using namespace Genode;
	struct Main;
}

struct Log_buf::Main
{
	Env &_env;

	enum { BUF_CAP = 4096 };

	char   _buf[BUF_CAP] { };
	size_t _fill = 0;

	Expanding_reporter _reporter { _env, "log", "log" };

	Sliced_heap _session_alloc { _env.ram(), _env.rm() };

	void _append(char const *src, size_t len)
	{
		size_t const fill_before = _fill;

		for (size_t i = 0; i < len; ++i) {
			unsigned char const c = (unsigned char)src[i];

			/* strip ANSI CSI sequences: ESC '[' 0x20..0x3F* 0x40..0x7E */
			if (c == 0x1b) {
				++i;
				if (i < len && (unsigned char)src[i] == '[') {
					++i;
					/* ECMA-48 §5.4: parameter/intermediate bytes are 0x20-0x3F only;
					 * C0 controls (0x00-0x1F) abort the sequence. */
					while (i < len && (unsigned char)src[i] >= 0x20
					               && (unsigned char)src[i] <  0x40) ++i;
				}
				/* for-loop ++i will skip the final byte of the sequence */
				continue;
			}

			if (_fill == BUF_CAP) {
				/* keep the most-recent half, drop the oldest half */
				size_t const keep = BUF_CAP / 2;
				memmove(_buf, _buf + keep, keep);
				_fill = keep;
			}
			_buf[_fill++] = (char)c;
		}

		if (_fill != fill_before)
			_reporter.generate_xml([&] (Xml_generator &xml) {
				xml.append_sanitized(_buf, _fill);
			});
	}

	struct Session : Rpc_object<Log_session>
	{
		Main &_main;
		explicit Session(Main &main) : _main(main) { }

		void write(Log_session::String const &str) override
		{
			if (!str.valid_string()) return;
			char const *s = str.string();
			_main._append(s, strlen(s));
		}
	};

	struct Root : Root_component<Session>
	{
		Main &_main;

		Create_result _create_session(char const *) override
		{
			return *new (md_alloc()) Session(_main);
		}

		Root(Env &env, Allocator &alloc, Main &main)
		: Root_component<Session>(env.ep(), alloc), _main(main) { }
	} _root { _env, _session_alloc, *this };

	explicit Main(Env &env) : _env(env)
	{
		env.parent().announce(env.ep().manage(_root));
	}
};

void Component::construct(Genode::Env &env)
{
	static Log_buf::Main main { env };
}
