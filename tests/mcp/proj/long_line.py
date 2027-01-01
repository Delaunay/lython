# the fixture of the MCP tools: a file with no diagnostic at all, and one line of 311 characters
# where every character after the call is two bytes (607 bytes in all). The tools bound the source
# lines they answer with 200 **characters** (bounded_text, src/mcp/tools.cpp): the bound counts
# characters and cuts on a character boundary, so the line below is cut after its 200th character
# and `...` is appended -- 203 UTF-8 characters and 387 bytes, not 200 bytes, which would leave the
# sequence the cut lands in half read.
#
# The long line is the call of `wide` and the comment it opens: the comment holds 296 characters,
# every one of them a two byte one, so the 200th character of the line is the first byte of a
# two byte sequence and the 201st its continuation. Every character below is XID_Continue of
# python's own, so the file parses cleanly, analyses cleanly and imports nothing -- the fixture of
# the `lython_mcp` ctest keeps its "2 error(s), 0 warning(s)" however many files it holds.
def wide(n):
    return n


    wide(1)  # µßàáâãäåæçèéêëìíîïðñòóôõöøùúûüýþÿāăąćĉċčďđēĕėęěĝğġģĥħĩīĭįıĳĵķĸĺļľŀłńņňŉŋōŏőœŕŗřśŝşšţťŧũūŭůűųŵŷźżžſƀƃƅƈƌƍƒƕƙƚƛƞơƣƥƨƪƫƭưƴƶƹƺƽƾƿǆǉǌǎǐǒǔǖǘǚǜǝǟǡǣǥǧǩǫǭǯǰǳǵǹǻǽǿȁȃȅȇȉȋȍȏȑȓȕȗșțȝȟȡȣȥȧȩȫȭȯȱȳȴȵȶȷȸȹȼȿɀɂɇɉɋɍɏɐɑɒɓɔɕɖɗɘəɚɛɜɝɞɟɠɡɢɣɤɥɦɧɨɩɪɫɬɭɮɯɰɱɲɳɴɵɶɷɸɹɺɻɼɽɾɿʀʁʂʃʄʅʆʇʈʉʊʋʌʍʎʏʐʑʒʓʕʖʗʘʙʚʛʜʝʞʟʠʡʢʣʤʥʦʧʨʩʪʫʬʭʮʯͱͳͷͻͼͽΐ
