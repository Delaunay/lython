#include "format_spec.h"

#include <cctype>

namespace lython {

String FormatSpecifier::__str__() const {
    StringStream ss;
    if (fill != '\0')
        ss << fill;
    if (align != '\0')
        ss << align;
    if (sign != '\0')
        ss << sign;
    if (zero_neg != '\0')
        ss << zero_neg;
    if (alternate != '\0')
        ss << alternate;
    if (pad != '\0')
        ss << pad;
    if (has_width)
        ss << width;
    if (grouping != '\0')
        ss << grouping;
    if (has_precision)
        ss << "." << precision;
    if (type != '\0')
        ss << type;
    return ss.str();
}

String FormatSpecifier::__repr__() const {
    StringStream ss;
    bool         needs_comma = false;

    auto p = [&](String name, auto val) {
        if (needs_comma) {
            ss << ", ";
        }
        ss << name << "=" << val;
        needs_comma = true;
    };

    ss << "Fmt(";
    if (fill != '\0')
        p("fill", fill);
    if (align != '\0')
        p("align", align);
    if (sign != '\0')
        p("sign", sign);
    if (zero_neg != '\0')
        p("z", zero_neg);
    if (alternate != '\0')
        p("alternate", alternate);
    if (pad != '\0')
        p("pad", pad);
    if (has_width)
        p("width", width);
    if (grouping != '\0')
        p("grouping", grouping);
    if (has_precision)
        p("precision", precision);
    if (type != '\0')
        p("type", type);
    ss << ")";
    return ss.str();
}

static bool one_of(const char* chars, char c) {
    for (const char* p = chars; *p != '\0'; p++) {
        if (*p == c) {
            return true;
        }
    }
    return false;
}

bool FormatSpecifier::is_float() const { return one_of("eEfFgG%", type); }
bool FormatSpecifier::is_integer() const { return one_of("bcdoxX", type); }
bool FormatSpecifier::is_undefined() const { return type == '\0'; }

FormatSpecifier FormatSpecifier::parse(String const& buffer) {
    FormatSpecifier spec;
    std::size_t     n = buffer.size();
    std::size_t     i = 0;

    auto is_align = [](char c) { return one_of("<>=^", c); };

    // [[fill]align]: the fill is any character followed by an alignment
    if (n >= 2 && is_align(buffer[1])) {
        spec.fill  = buffer[0];
        spec.align = buffer[1];
        i          = 2;
    } else if (n >= 1 && is_align(buffer[0])) {
        spec.align = buffer[0];
        i          = 1;
    }

    if (i < n && one_of("+- ", buffer[i])) {
        spec.sign = buffer[i++];
    }
    if (i < n && buffer[i] == 'z') {
        spec.zero_neg = buffer[i++];
    }
    if (i < n && buffer[i] == '#') {
        spec.alternate = buffer[i++];
    }
    if (i < n && buffer[i] == '0') {
        spec.pad = buffer[i++];
    }

    std::size_t start = i;
    while (i < n && std::isdigit((unsigned char)buffer[i])) {
        i++;
    }
    if (i > start) {
        spec.has_width = true;
        spec.width     = std::strtoull(buffer.substr(start, i - start).c_str(), nullptr, 10);
    }

    if (i < n && one_of(",_", buffer[i])) {
        spec.grouping = buffer[i++];
    }

    if (i < n && buffer[i] == '.') {
        i++;
        start = i;
        while (i < n && std::isdigit((unsigned char)buffer[i])) {
            i++;
        }
        if (i == start) {
            spec.unparsed = buffer.substr(start - 1);
            return spec;  // "Format specifier missing precision"
        }
        spec.has_precision = true;
        spec.precision     = std::strtoull(buffer.substr(start, i - start).c_str(), nullptr, 10);
    }

    if (i < n && one_of("bcdoxXneEfFgG%s", buffer[i])) {
        spec.type = buffer[i++];
    }

    spec.valid = i == n;
    if (!spec.valid) {
        spec.unparsed = buffer.substr(i);
    }
    return spec;
}

}  // namespace lython
