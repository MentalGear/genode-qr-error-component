/*
 * \brief  Sculpt diagnostic model: parse runtime reports into a QR payload
 * \detail Pure logic over Genode reports (no sessions): failure detection, a
 *         dedup signature, a human-readable summary, the compact binary wire
 *         bundle, and a mailto: URL.  Header-only, base-only.  Reusable by any
 *         component that wants to turn Sculpt's reports into a diagnostic
 *         payload.  The caller owns the ROM sessions and passes live nodes +
 *         a few extracted scalars via 'Inputs'.
 */

#ifndef _INCLUDE__DIAG_MODEL__MODEL_H_
#define _INCLUDE__DIAG_MODEL__MODEL_H_

#include <base/node.h>
#include <util/string.h>
#include <qr_gfx/overlay.h>   /* Qr_gfx::Header as the summary line container */

namespace Diag_model {

	using namespace Genode;

	/* wire-format versioning: bump FORMAT_VER whenever the field layout changes */
	enum { QR_MAGIC = 0x51 /*'Q'*/, FORMAT_VER = 3 };

	enum {                        /* field tags */
		TAG_BUILD   = 0x01,       /* build/version string                   */
		TAG_UPTIME  = 0x02,       /* uptime ms (u32) -- log correlation     */
		TAG_FAIL    = 0x03,       /* failed child: name + exit value (u16)  */
		TAG_PCI_USB = 0x04,       /* USB host controller: vendor,device     */
		TAG_USBDEV  = 0x05,       /* USB device: vendor,product,class       */
		TAG_LOG     = 0x06,       /* recent log tail (u8-len-prefixed, <=255)*/
		TAG_TRUNC   = 0xfe,       /* bundle was truncated to fit            */
		TAG_END     = 0xff,
	};

	/* headroom kept free while packing failures so the trailing fields always fit */
	enum { FAIL_CAP_HEADROOM = 80 };

	struct Packer;
	struct Failure;
	struct Inputs;

	template <typename FN>
	inline unsigned for_each_failure(Node const &state, FN const &fn);

	inline uint64_t signature(Node const &state);
	inline void     build_summary(Qr_gfx::Header &out, Inputs const &in);
	inline size_t   pack_binary(unsigned char *buf, size_t cap,
	                            Inputs const &in, bool minimal,
	                            unsigned &n_failures);
	inline size_t   build_mailto(char *url, size_t cap,
	                             String<64> const &to, Inputs const &in);
}


/* Bounds-checked, reservation-based binary writer (never desyncs). */
struct Diag_model::Packer
{
	unsigned char *buf; size_t cap, len = 0; bool truncated = false;

	Packer(unsigned char *b, size_t c) : buf(b), cap(c) { }

	bool reserve(size_t n) {
		if (len + n > cap) { truncated = true; return false; }
		return true;
	}
	void u8 (unsigned char v)  { if (reserve(1)) buf[len++] = v; }
	void u16(uint16_t v)       { if (reserve(2)) { buf[len++]=(uint8_t)(v&0xff); buf[len++]=(uint8_t)(v>>8); } }
	void u32(uint32_t v)       { if (reserve(4)) { for (int i=0;i<4;i++) buf[len++]=(v>>(8*i))&0xff; } }
	void str(char const *s, size_t n) {
		if (n > 255) n = 255;
		if (!reserve(n + 1)) return;       /* atomic: all-or-nothing */
		buf[len++] = (unsigned char)n;
		for (size_t i = 0; i < n; i++) buf[len++] = s[i];
	}
	void tag(unsigned char t) { u8(t); }
};


struct Diag_model::Failure { String<64> name; long code; };

/* everything the formatters need; the caller passes live ROM nodes and the
 * extracted scalars as lvalues (Node is noncopyable, hence references) */
struct Diag_model::Inputs
{
	Node const &state, &pci, &usb;
	uint64_t    uptime_ms;
	String<48>  const &build;      /* build_info version, empty if absent */
	String<512> const &log;        /* decoded log tail, empty if absent   */
};


/* collect ALL failed/stuck children (state="incomplete" or non-zero exit) */
template <typename FN>
inline unsigned Diag_model::for_each_failure(Node const &state, FN const &fn)
{
	unsigned n = 0;
	state.for_each_sub_node("child", [&] (Node const &child) {
		bool const stuck  = child.attribute_value("state", String<16>()) == "incomplete";
		bool const exited = child.has_attribute("exited");
		long const ev     = child.attribute_value("exited", 0L);
		if (stuck || (exited && ev != 0)) {
			fn(Failure { child.attribute_value("binary", String<64>("?")),
			             exited ? ev : -1 });
			n++;
		}
	});
	return n;
}


inline Genode::uint64_t Diag_model::signature(Node const &state)
{
	uint64_t sig = 0;
	for_each_failure(state, [&] (Failure const &f) {
		for (size_t i = 0; i < f.name.length(); i++)
			sig = sig*131 + (unsigned char)f.name.string()[i];
		sig = sig*131 + (uint64_t)f.code;
	});
	return sig;
}


inline void Diag_model::build_summary(Qr_gfx::Header &L, Inputs const &in)
{
	L.add("qr_diag diagnostic report");
	if (in.build.length() > 1) L.add(String<96>("build: ", in.build));
	L.add(String<96>("uptime: ", in.uptime_ms, " ms"));

	for_each_failure(in.state, [&] (Failure const &f) {
		L.add(String<96>("FAIL ", f.name, " (exit ", f.code, ")")); });

	in.pci.for_each_sub_node("device", [&] (Node const &d) {
		bool usb = false; unsigned vid = 0, did = 0;
		d.with_optional_sub_node("pci-config", [&] (Node const &c) {
			unsigned const cls = c.attribute_value("class",    0U);
			unsigned const sub = c.attribute_value("subclass", 0U);
			if (sub) { if (cls == 0x0c && sub == 0x03) usb = true; }
			else     { if ((cls >> 8) == 0x0c03)       usb = true; }
			if (usb) { vid = c.attribute_value("vendor_id", 0U);
			           did = c.attribute_value("device_id", 0U); } });
		if (usb) L.add(String<96>("pci-usb ", Hex(vid), ":", Hex(did))); });

	in.usb.for_each_sub_node("device", [&] (Node const &d) {
		L.add(String<96>("usb ", Hex(d.attribute_value("vendor_id", 0U)),
		                 ":", Hex(d.attribute_value("product_id", 0U)),
		                 " cls ", Hex(d.attribute_value("class", 0U)))); });

	char const *p = in.log.string();
	bool first = true;
	while (*p && L.n < Qr_gfx::Header::MAX) {
		char const *end = p;
		while (*end && *end != '\n') ++end;
		size_t const n = (size_t)(end - p);
		if (n > 0) {
			if (first) { L.add(String<96>("log> ", Cstring(p, n))); first = false; }
			else         L.add(String<96>("  | ", Cstring(p, n)));
		}
		p = (*end == '\n') ? end + 1 : end;
	}
}


/* pack the bundle; minimal=true drops the device/log lists (graceful fallback) */
inline Genode::size_t Diag_model::pack_binary(unsigned char *buf, size_t cap,
                                              Inputs const &in, bool minimal,
                                              unsigned &n_failures)
{
	Packer p(buf, cap);

	p.u8(QR_MAGIC); p.u8(FORMAT_VER);
	p.tag(TAG_UPTIME); p.u32((uint32_t)in.uptime_ms);

	if (in.build.length() > 1) { p.tag(TAG_BUILD); p.str(in.build.string(), in.build.length()-1); }

	n_failures = for_each_failure(in.state, [&] (Failure const &f) {
		if (p.len > cap - FAIL_CAP_HEADROOM) { p.truncated = true; return; }
		p.tag(TAG_FAIL);
		p.str(f.name.string(), f.name.length()-1);
		p.u16((uint16_t)f.code);
	});

	if (!minimal) {
		in.pci.for_each_sub_node("device", [&] (Node const &d) {
			bool usb = false; uint16_t vid = 0, did = 0;
			d.with_optional_sub_node("pci-config", [&] (Node const &c) {
				unsigned const cls = c.attribute_value("class",    0U);
				unsigned const sub = c.attribute_value("subclass", 0U);
				if (sub) { if (cls == 0x0c && sub == 0x03) usb = true; }
				else     { if ((cls >> 8) == 0x0c03)       usb = true; }
				if (usb) { vid = (uint16_t)c.attribute_value("vendor_id", 0U);
				           did = (uint16_t)c.attribute_value("device_id", 0U); } });
			if (usb && p.reserve(5)) { p.tag(TAG_PCI_USB); p.u16(vid); p.u16(did); } });

		in.usb.for_each_sub_node("device", [&] (Node const &d) {
			if (!p.reserve(6)) return;
			p.tag(TAG_USBDEV);
			p.u16((uint16_t)d.attribute_value("vendor_id",  0U));
			p.u16((uint16_t)d.attribute_value("product_id", 0U));
			p.u8 ((unsigned char)d.attribute_value("class", 0U)); });

		if (in.log.length() > 1) { p.tag(TAG_LOG); p.str(in.log.string(), in.log.length()-1); }
	}

	if (p.truncated) p.tag(TAG_TRUNC);
	p.tag(TAG_END);
	return p.len;
}


/* build 'mailto:<to>?subject=...&body=<percent-encoded lines>' (RFC 6068);
 * returns the URL length, or 0 on overflow */
inline Genode::size_t Diag_model::build_mailto(char *url, size_t cap,
                                               String<64> const &to,
                                               Inputs const &in)
{
	static char const H[] = "0123456789ABCDEF";
	Qr_gfx::Header L; build_summary(L, in);
	size_t const max = cap - 1;
	size_t o = 0;

	auto put = [&] (char const *s) { while (*s && o < max) url[o++] = *s++; };
	auto pct = [&] (char const *s) {
		while (*s && o + 3 <= max) {
			unsigned char c = (unsigned char)*s++;
			if ((c>='A'&&c<='Z')||(c>='a'&&c<='z')||
			    (c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~') { url[o++] = (char)c; }
			else if (c == ' ') { url[o++] = '+'; }
			else { url[o++]='%'; url[o++]=H[c>>4]; url[o++]=H[c&0xf]; }
		}
	};

	put("mailto:"); put(to.string());
	put("?subject=Genode+diagnostic+report&body=");
	for (unsigned i = 0; i < L.n; i++) { if (i > 0) put("%0A"); pct(L.l[i].string()); }
	if (o >= max) return 0;
	url[o] = '\0';
	return o;
}

#endif /* _INCLUDE__DIAG_MODEL__MODEL_H_ */
