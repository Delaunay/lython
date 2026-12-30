#include "libtest_fuzzer.h"

//
// XML expressions (lython extension, JSX like)
//
//  <div class="a" value={x}>text {expr} <br/></div>
//
namespace lython {
namespace grammar {

Branch* xml_value() {
    return Builder::make("xml_value", [](Builder& self) {
        self.either()
            .string()
            .group().atom("{").expr().atom("}").end()
            .expect(xml())
        .end();
    });
}

Branch* xml_attribute() {
    return Builder::make("xml_attribute", [](Builder& self) {
        self.atom(" ").identifier().atom("=").expect(xml_value());
    });
}

Branch* xml_children() {
    return Builder::make("xml_children", [](Builder& self) {
        self.either()
            .fstring_text()
            .group().atom("{").expr().atom("}").end()
            .expect(xml())
        .end();
    });
}

Branch* xml_self_closing() {
    return Builder::make("xml_self_closing", [](Builder& self) {
        self.atom("<")
            .identifier()
            .multiple(3).expect(xml_attribute()).end()
            .atom("/>");
    });
}

Branch* xml_closing() {
    return Builder::make("xml_closing", [](Builder& self) {
        self.atom("<")
            .push_tag()
            .multiple(3).expect(xml_attribute()).end()
            .atom(">")
            .multiple(3).expect(xml_children()).end()
            .atom("</")
            .pop_tag()
            .atom(">");
    });
}

Branch* xml_frag() {
    return Builder::make("xml_frag", [](Builder& self) {
        self.atom("<>")
            .multiple(3).expect(xml_children()).end()
            .atom("</>");
    });
}

Branch* xml() {
    return Builder::make("xml", [](Builder& self) {
        self.either()
            .expect(xml_closing())
            .expect(xml_self_closing())
            .expect(xml_frag())
        .end();
    });
}

}  // namespace grammar
}  // namespace lython
