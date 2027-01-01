# the fixture of the MCP tools: a file with no diagnostic at all, and one line of 311 code points
# where the 15 of the call and of the comment it opens are one byte each and the 296 after them are
# two bytes each (607 bytes in all). The tools bound the source lines they answer with 200 **code
# points** (bounded_text, src/mcp/tools.cpp): the bound counts code points and cuts on a code point
# boundary, so the line below is cut after its 200th code point and `...` is appended -- 203 UTF-8
# code points and 388 bytes in all, not the 203 bytes a bound that counted bytes would have answered
# (200 + 3), which would leave the sequence the cut lands in half read.
#
# The long line is the call of `wide` and the comment it opens: the comment holds 296 code points,
# every one of them a two byte one, so the 200th code point of the line is the last byte of a two
# byte sequence and the 201st the first byte of the one the cut left out. Every code point below is
# XID_Continue of python's own, so the file parses cleanly, analyses cleanly and imports nothing --
# the fixture of the `lython_mcp` ctest keeps its "2 error(s), 0 warning(s)" however many files it
# holds.
def wide(n):
    return n


    wide(1)  # µßàáâãäåæçèéêëìíîïðñòóôõöøùúûüýþÿāăąćĉċčďđēĕėęěĝğġģĥħĩīĭįıĳĵķĸĺļľŀłńņňŉŋōŏőœŕŗřśŝşšţťŧũūŭůűųŵŷźżžſƀƃƅƈƌƍƒƕƙƚƛƞơƣƥƨƪƫƭưƴƶƹƺƽƾƿǆǉǌǎǐǒǔǖǘǚǜǝǟǡǣǥǧǩǫǭǯǰǳǵǹǻǽǿȁȃȅȇȉȋȍȏȑȓȕȗșțȝȟȡȣȥȧȩȫȭȯȱȳȴȵȶȷȸȹȼȿɀɂɇɉɋɍɏɐɑɒɓɔɕɖɗɘəɚɛɜɝɞɟɠɡɢɣɤɥɦɧɨɩɪɫɬɭɮɯɰɱɲɳɴɵɶɷɸɹɺɻɼɽɾɿʀʁʂʃʄʅʆʇʈʉʊʋʌʍʎʏʐʑʒʓʕʖʗʘʙʚʛʜʝʞʟʠʡʢʣʤʥʦʧʨʩʪʫʬʭʮʯͱͳͷͻͼͽΐ
