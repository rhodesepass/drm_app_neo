#include "card_input.h"
#include <string.h>

static const struct { char syllable[7]; const char *chars; } pinyin[] = {
#include "card_pinyin.inc"
};
static const char initials[] = "abcdefghjklmnopqrstwxyz";
enum { DONE, ERASE, PINYIN, LOWER, UPPER, NUMBER, SYMBOL, PUNCT, SPACE, CLEAR };
static const char *const actions[] = {
    "完成编辑", "退格", "拼音选字", "小写字母", "大写字母", "数字",
    "英文符号", "中文标点", "空格", "清空文字"
};
static const char *const sets[] = {
    [LOWER] = "abcdefghijklmnopqrstuvwxyz",
    [UPPER] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
    [NUMBER] = "0123456789",
    [SYMBOL] = "._-@#+!?,/:;~&=()[]{}<>*%$^|\\'\"\x60",
    [PUNCT] = "，。！？、：；“”‘’（）《》【】"
};
enum { GROUP_SIZE = 8 };

void card_input_begin(card_input_t *in, const char *value, size_t limit)
{
    *in = (card_input_t){ .limit = limit };
    strcpy(in->text, value);
}

int card_input_index(const card_input_t *in)
{
    return in->selected[in->page];
}

static const char *characters(const card_input_t *in)
{
    if (in->selected[INPUT_MENU] == PINYIN)
        return pinyin[in->first + in->selected[INPUT_SYLLABLE]].chars;
    return sets[in->selected[INPUT_MENU]];
}

static int char_width(const card_input_t *in)
{
    // 候选表中的汉字和全角标点均为三字节，已有名片内容则允许任意 UTF-8。
    int action = in->selected[INPUT_MENU];
    return action == PINYIN || action == PUNCT ? 3 : 1;
}

int card_input_count(const card_input_t *in)
{
    switch (in->page) {
    case INPUT_MENU: return sizeof(actions) / sizeof(actions[0]);
    case INPUT_INITIAL: return sizeof(initials) - 1;
    case INPUT_SYLLABLE: return in->syllables;
    default: break;
    }
    int n = (int)strlen(characters(in)) / char_width(in);
    if (in->page == INPUT_GROUP) return (n + GROUP_SIZE - 1) / GROUP_SIZE;
    n -= GROUP_SIZE * in->selected[INPUT_GROUP];
    return n > GROUP_SIZE ? GROUP_SIZE : n;
}

const char *card_input_label(const card_input_t *in, int index, char buf[32])
{
    switch (in->page) {
    case INPUT_MENU: return actions[index];
    case INPUT_INITIAL: buf[0] = initials[index]; buf[1] = 0; return buf;
    case INPUT_SYLLABLE: return pinyin[in->first + index].syllable;
    default: break;
    }
    int width = char_width(in);
    int start = in->page == INPUT_GROUP ? index * GROUP_SIZE :
                in->selected[INPUT_GROUP] * GROUP_SIZE + index;
    int bytes = width * (in->page == INPUT_GROUP ? GROUP_SIZE : 1);
    strncpy(buf, characters(in) + start * width, bytes);
    buf[bytes] = 0;
    return buf;
}

const char *card_input_hint(const card_input_t *in)
{
    if (in->full) return "字节数已满，请先退格";
    switch (in->page) {
    case INPUT_INITIAL: return "选拼音首字母，长按返回";
    case INPUT_SYLLABLE: return "选拼音（ü 用 v），长按返回";
    case INPUT_GROUP: return "选择字符组，长按返回";
    case INPUT_CHAR: return "轻触输入，长按返回";
    default: return "轻触选择，长按取消编辑";
    }
}

void card_input_move(card_input_t *in, int step)
{
    int count = card_input_count(in);
    in->selected[in->page] = (card_input_index(in) + step + count) % count;
    in->full = false;
}

static void append(card_input_t *in, const char *text)
{
    size_t len = strlen(in->text);
    in->full = len + strlen(text) > in->limit;
    if (!in->full) strcpy(in->text + len, text);
}

bool card_input_choose(card_input_t *in)
{
    int i = card_input_index(in);
    in->full = false;
    switch (in->page) {
    case INPUT_MENU:
        if (i == DONE) return true;
        if (i == ERASE) {
            size_t n = strlen(in->text);
            if (n) {
                do { --n; } while (n && (in->text[n] & 0xc0) == 0x80);
                in->text[n] = 0;
            }
        } else if (i == CLEAR) in->text[0] = 0;
        else if (i == SPACE) append(in, " ");
        else if (i == PINYIN) in->page = INPUT_INITIAL;
        else {
            in->selected[INPUT_GROUP] = 0;
            in->page = INPUT_GROUP;
        }
        break;
    case INPUT_INITIAL: {
        int n = sizeof(pinyin) / sizeof(pinyin[0]);
        int first = 0;
        while (first < n && pinyin[first].syllable[0] != initials[i]) ++first;
        int end = first;
        while (end < n && pinyin[end].syllable[0] == initials[i]) ++end;
        if (first == end) break;
        in->first = first;
        in->syllables = end - first;
        in->selected[INPUT_SYLLABLE] = 0;
        in->page = INPUT_SYLLABLE;
        break;
    }
    case INPUT_SYLLABLE:
        in->selected[INPUT_GROUP] = 0;
        in->page = INPUT_GROUP;
        break;
    case INPUT_GROUP:
        in->selected[INPUT_CHAR] = 0;
        in->page = INPUT_CHAR;
        break;
    case INPUT_CHAR: {
        char buf[32];
        append(in, card_input_label(in, i, buf));
        in->page = in->full ? INPUT_MENU :
                   in->selected[INPUT_MENU] == PINYIN ? INPUT_INITIAL : INPUT_GROUP;
        break;
    }
    }
    return false;
}

bool card_input_back(card_input_t *in)
{
    in->full = false;
    switch (in->page) {
    case INPUT_MENU: return true;
    case INPUT_INITIAL: in->page = INPUT_MENU; break;
    case INPUT_SYLLABLE: in->page = INPUT_INITIAL; break;
    case INPUT_GROUP: in->page = in->selected[INPUT_MENU] == PINYIN ? INPUT_SYLLABLE : INPUT_MENU; break;
    case INPUT_CHAR: in->page = INPUT_GROUP; break;
    }
    return false;
}
