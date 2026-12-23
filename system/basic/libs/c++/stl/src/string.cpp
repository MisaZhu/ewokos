#include "string"
#include <ewoksys/klog.h>

extern "C" int ewok_ptr_in_heap(const void* p);

namespace std {

static char* alloc_string_buffer(size_t size) {
    if (size == 0) {
        size = 1;
    }
    char* data = (char*)malloc(size);
    if (data) {
        data[0] = '\0';
    }
    return data;
}

static void set_empty_string_state(char*& data, size_t& length, size_t& capacity) {
    data = alloc_string_buffer(1);
    length = 0;
    capacity = data ? 1 : 0;
}

string::string() : data_(nullptr), length_(0), capacity_(1) {
    data_ = alloc_string_buffer(1);
    if (!data_) {
        capacity_ = 0;
    }
}

string::string(const string& str) {
    length_ = str.length_;
    capacity_ = str.capacity_;

    /* Trap a corrupted or type-punned source object (e.g. a const char* cast
     * to string&) before the byte loop below runs off the heap: a real string
     * always has length_ + 1 <= capacity_. Log the caller so the bad site can
     * be located in the disassembly.
     *
     * IMPORTANT: str.data_ is exactly the field we suspect is corrupt, so it
     * must NOT be passed to a %s conversion - vsnprintf would strlen() it and
     * take a second data abort inside the diagnostic itself (observed:
     * strlen(0x8000000000000010) from the %.16s below). Only dereference it
     * when ewok_ptr_in_heap() says the address lies inside the live trunk
     * heap; otherwise report the raw pointer and a placeholder. */
    if (length_ + 1 > capacity_ || capacity_ > (size_t)64 * 1024 * 1024) {
        const char* head = "(bad)";
        if (str.data_ != nullptr && ewok_ptr_in_heap(str.data_)) {
            head = str.data_;
        }
        slog("[stl] bad string copy: obj=%p len=%u cap=%u data=%p caller=%p head=%.16s\n",
             &str, (unsigned)length_, (unsigned)capacity_, str.data_,
             __builtin_return_address(0),
             head);
        length_ = 0;
        capacity_ = 1;
        /* Not set_empty_string_state(): this trap must not reference operator
         * new/delete, or the linker extracts new_delete.o out of
         * libewokstl.a and it collides with libcxx.a's cxx.o (see the
         * cxx_runtime.cpp comment). */
        data_ = alloc_string_buffer(1);
        if (!data_) {
            capacity_ = 0;
        }
        return;
    }

    data_ = alloc_string_buffer(capacity_);
    if (!data_) {
        length_ = 0;
        capacity_ = 0;
        return;
    }
    for (size_t i = 0; i < length_; i++) {
        data_[i] = str.data_[i];
    }
    data_[length_] = '\0';
}


string::string(const string& str, size_t pos, size_t len) : data_(nullptr), length_(0), capacity_(0) {
    /* Same clamp as substr(): an unclamped pos underflowed str.length_ - pos
       for len == npos, and with an explicit len the copy loop below read past
       the source buffer. */
    if (pos > str.length_) {
        pos = str.length_;
    }
    if (len == npos || len > str.length_ - pos) {
        len = str.length_ - pos;
    }
    length_ = len;
    capacity_ = len + 1;
    data_ = alloc_string_buffer(capacity_);
    if (!data_) {
        length_ = 0;
        capacity_ = 0;
        return;
    }
    for (size_t i = 0; i < length_; i++) {
        data_[i] = str.data_[pos + i];
    }
    data_[length_] = '\0';
}

string::string(const char* s) : data_(nullptr), length_(0), capacity_(0) {
    if (s == nullptr) {
        set_empty_string_state(data_, length_, capacity_);
        return;
    }

    const char* begin = s;
    while (*begin++) {
        length_ += 1;
        capacity_ += 1;
    }

    capacity_ += 1;

    data_ = alloc_string_buffer(capacity_);
    if (!data_) {
        length_ = 0;
        capacity_ = 0;
        return;
    }
    for (size_t i = 0; i < length_; i++) {
        data_[i] = *s++;
    }
    data_[length_] = '\0';
}

string::string(const char* s, size_t n) : data_(nullptr), length_(n), capacity_(n) {
    capacity_ += 1;

    data_ = alloc_string_buffer(capacity_);
    if (!data_) {
        length_ = 0;
        capacity_ = 0;
        return;
    }
    for (size_t i = 0; i < length_; i++) {
        data_[i] = *s++;
    }
    data_[length_] = '\0';
}

string::string(size_t n, char c) : data_(nullptr), length_(n), capacity_(n) {
    capacity_ += 1;

    data_ = alloc_string_buffer(capacity_);
    if (!data_) {
        length_ = 0;
        capacity_ = 0;
        return;
    }
    for (size_t i = 0; i < length_; i++) {
        data_[i] = c;
    }
    data_[length_] = '\0';
}

string::~string() {
    free(data_);
}

string& string::operator=(const string& str) {
    if (&str != this) {
        size_t newLength = str.length_;
        size_t newCapacity = str.capacity_;
        char* newData = alloc_string_buffer(newCapacity);
        if (!newData) {
            return *this;
        }
        for (size_t i = 0; i < newLength; i++) {
            newData[i] = str.data_[i];
        }
        newData[newLength] = '\0';
        free(data_);
        data_ = newData;
        length_ = newLength;
        capacity_ = newCapacity;
        for (size_t i = 0; i < length_; i++) {
            ;
        }
    }

    return *this;
}

string& string::operator=(const char* s) {
    if (s != nullptr) {
        size_t newLength = 0;
        size_t newCapacity = 0;

        const char* begin = s;
        while (*begin++) {
            newLength += 1;
            newCapacity += 1;
        }

        newCapacity += 1;
        char* newData = alloc_string_buffer(newCapacity);
        if (!newData) {
            return *this;
        }
        for (size_t i = 0; i < newLength; i++) {
            newData[i] = *s++;
        }
        newData[newLength] = '\0';

        free(data_);
        data_ = newData;
        length_ = newLength;
        capacity_ = newCapacity;
    }

    return *this;
}

string& string::operator=(char c) {
    size_t newLength = (c == '\0') ? 0 : 1;
    size_t newCapacity = (c == '\0') ? 1 : 2;
    char* newData = alloc_string_buffer(newCapacity);
    if (!newData) {
        return *this;
    }
    if (c == '\0') {
        newLength = 0;
    } else {
        newData[0] = c;
    }
    newData[newLength] = '\0';
    free(data_);
    data_ = newData;
    length_ = newLength;
    capacity_ = newCapacity;

    return *this;
}

size_t string::size() const {
    return length_;
}

size_t string::length() const {
    return length_;
}

size_t string::max_size() const {
    return -1;
}

void string::resize(size_t n) {
    if (n != length_) {
        char* newData = alloc_string_buffer(n + 1);
        if (!newData) {
            return;
        }
        size_t newLength = 0;

        if (n < length_) {
            newLength = n;
        } else {
            newLength = length_;
        }

        for (size_t i = 0; i < newLength; i++) {
            newData[i] = data_[i];
        }
        /* std::resize(n) value-initializes the appended characters; the
           malloc buffer holds garbage, so fill the grown tail with '\0'
           instead of exposing uninitialized heap bytes. */
        for (size_t i = newLength; i < n; i++) {
            newData[i] = '\0';
        }
        newData[n] = '\0';

        free(data_);
        data_ = newData;
        length_ = n;
        capacity_ = length_ + 1;
    }
}

void string::resize(size_t n, char c) {
    size_t oldLength = length_;
    resize(n);

    if (oldLength < length_) {
        for (size_t i = oldLength; i < length_; i++) {
            data_[i] = c;
        }
        data_[length_] = '\0';
    }
}

size_t string::capacity() const {
    return capacity_;
}

void string::reserve(size_t n) {
    if (n > (capacity_ - 1)) {
        char* newData = alloc_string_buffer(n + 1);
        if (!newData) {
            return;
        }

        for (size_t i = 0; i < length_; i++) {
            newData[i] = data_[i];
        }
        newData[length_] = '\0';
        free(data_);
        data_ = newData;
        capacity_ = n + 1;
    }
}

void string::clear() {
    free(data_);
    set_empty_string_state(data_, length_, capacity_);
}

bool string::empty() const {
    return length_ == 0;
}

char& string::operator[](size_t pos) {
    assert(pos < length_);
    return data_[pos];
}

const char& string::operator[](size_t pos) const {
    assert(pos < length_);
    return data_[pos];
}

char& string::at(size_t pos) {
    assert(pos < length_);
    return data_[pos];
}

const char& string::at(size_t pos) const {
    assert(pos < length_);
    return data_[pos];
}

char& string::front() {
    assert(length_ > 0);
    return data_[0];
}

const char& string::front() const {
    assert(length_ > 0);
    return data_[0];
}

char& string::back() {
    assert(length_ > 0);
    return data_[length_ - 1];
}

const char& string::back() const {
    assert(length_ > 0);
    return data_[length_ - 1];
}

void string::pop_back() {
    assert(length_ > 0);
    if (length_ > 0) {
        --length_;
        data_[length_] = '\0';
    }
}

string& string::operator+=(const string& str) {
    size_t newSize = length_ + str.length_;
    if (newSize > (capacity_ - 1)) {
        char* newData = alloc_string_buffer(newSize + 1);
        if (!newData) {
            return *this;
        }

        for (size_t i = 0; i < length_; i++) {
            newData[i] = data_[i];
        }

        free(data_);
        data_ = newData;
    }

    size_t idx = 0;
    for (size_t i = length_; i < newSize; i++) {
        data_[i] = str.data_[idx++];
    }
    data_[newSize] = '\0';
    length_ = newSize;
    capacity_ = length_ + 1;

    return *this;
}

string& string::operator+=(const char* s) {
    return (*this) += string(s);
}

string& string::operator+=(char c) {
    /* capacity_ counts the terminator slot.  The old code grew the buffer
       by exactly one slot AND did capacity_ += 1 even when no allocation
       happened: after a reserve() the recorded capacity drifted past the
       real buffer and the growth test never fired again, writing off the
       end of the allocation.  Only update capacity_ when we actually
       allocate, and double so char-by-char building stays amortized O(n). */
    if (length_ + 2 > capacity_) {
        size_t newCapacity = capacity_ * 2;
        if (newCapacity < length_ + 2) {
            newCapacity = length_ + 2;
        }
        char* newData = alloc_string_buffer(newCapacity);
        if (!newData) {
            return *this;
        }

        for (size_t i = 0; i < length_; i++) {
            newData[i] = data_[i];
        }

        free(data_);
        data_ = newData;
        capacity_ = newCapacity;
    }

    data_[length_] = c;
    data_[length_ + 1] = '\0';
    length_ += 1;

    return *this;
}

string& string::append(const string& str) {
    return (*this += str);
}

string& string::append(const string& str, size_t subpos, size_t sublen) {
    return (*this += str.substr(subpos, sublen));
}

string& string::append(const char* s) {
    return (*this += s);
}

string& string::append(const char* s, size_t n) {
    string str(s, n);
    return (*this += str);
}

string& string::append(size_t n, char c) {
    string str(n, c);
    return (*this += str);
}

void string::push_back(char c) {
    *this += c;
}

string& string::assign(const string& str) {
    return (*this = str);
}

string& string::assign(const string& str, size_t subpos, size_t sublen) {
    return (*this = str.substr(subpos, sublen));
}

string& string::assign(const char* s) {
    return (*this = s);
}

string& string::assign(const char* s, size_t n) {
    string str(s, n);
    return (*this = str);
}

string& string::assign(size_t n, char c) {
    string str(n, c);
    return (*this = str);
}

string& string::insert(size_t pos, const string& str) {
    /* House style (erase/replace/substr): assert then clamp instead of
       throwing.  An unclamped pos > length_ underflowed length_ - pos in
       the in-place branch and read past the buffer in the grow branch. */
    assert(pos <= length_);
    if (pos > length_) {
        pos = length_;
    }

    /* Self-insert: the in-place branch copies str.data_ forward over a
       region that overlaps it, which corrupts the source mid-copy.  Insert
       from a detached copy instead. */
    if (&str == this) {
        string tmp(str);
        return insert(pos, tmp);
    }

    size_t newLength = length_ + str.length_;

    if (newLength > (capacity_ - 1)) {
        // Allocate enough space and insert the string
        char* newData = alloc_string_buffer(newLength + 1);
        if (!newData) {
            return *this;
        }

        size_t endIdx = 0;
        for (; endIdx < pos; endIdx++) {
            newData[endIdx] = data_[endIdx];
        }

        size_t endPos = pos + str.length_;
        size_t idx = 0;
        for (size_t i = pos; i < endPos; i++) {
            newData[i] = str.data_[idx++];
        }

        for (size_t i = endPos; i < newLength; i++) {
            newData[i] = data_[endIdx++];
        }

        free(data_);
        data_ = newData;
        capacity_ = newLength + 1;

        data_[newLength] = '\0';
    } else {
        size_t bufferSize = length_ - pos;
        char* buffer = bufferSize ? (char*)malloc(bufferSize) : nullptr;
        if (bufferSize && !buffer) {
            return *this;
        }

        // Start by copying the portion after the insertion position
        size_t idx = 0;
        for (size_t i = pos; i < length_; i++) {
            buffer[idx++] = data_[i];
        }

        // Overwrite the part that we just copied with the string to insert and append back the buffer
        idx = 0;
        size_t endPos = pos + str.length_;
        for (size_t i = pos; i < endPos; i++) {
            data_[i] = str.data_[idx++];
        }

        idx = 0;
        for (size_t i = endPos; i < newLength; i++) {
            data_[i] = buffer[idx++];
        }

        free(buffer);
    }

    length_ = newLength;

    return *this;
}

string& string::insert(size_t pos, const string& str, size_t subpos, size_t sublen) {
    if (str == "") {
        return *this;
    }

    return insert(pos, str.substr(subpos, sublen));
}

string& string::insert(size_t pos, const char* s) {
    string str(s);
    return insert(pos, str);
}

string& string::insert(size_t pos, const char* s, size_t n) {
    string str(s, n);
    return insert(pos, str);
}

string& string::insert(size_t pos, size_t n, char c) {
    string str(n, c);
    return insert(pos, str);
}

string& string::erase(size_t pos, size_t len) {
    if (pos == 0 && len == npos) {
        clear();
    } else {
        /* std: erase(pos) with pos == size() erases nothing; only pos > size()
         * is out of range. A hard assert here aborted xBrowser while parsing
         * CSS declarations such as "--x:;" (pos+1 == size()). */
        if (pos >= length_) {
            return *this;
        }

        /* std clamps len to the characters actually available; without this,
           length_ - pos - len below underflows for any len > length_ - pos
           (e.g. erase(1, npos - 1)), producing a huge or wrapped rightSize
           and a wrapped source index pos + len that reads wild memory. */
        if (len > length_ - pos) {
            len = length_ - pos;
        }

        // Copy the left part of the buffer
        char* leftBuffer = pos ? (char*)malloc(pos) : nullptr;
        if (pos && !leftBuffer) {
            return *this;
        }
        for (size_t i = 0; i < pos; i++) {
            leftBuffer[i] = data_[i];
        }

        // Copy the right part of the buffer
        size_t rightSize = length_ - pos - len;
        char* rightBuffer = rightSize ? (char*)malloc(rightSize) : nullptr;
        if (rightSize && !rightBuffer) {
            free(leftBuffer);
            return *this;
        }

        size_t idx = pos + len;
        for (size_t i = 0; i < rightSize; i++) {
            rightBuffer[i] = data_[idx++];
        }

        // Resize and concatenate the two buffers
        free(data_);
        length_ = pos + rightSize;
        capacity_ = length_ + 1;
        data_ = alloc_string_buffer(capacity_);
        if (!data_) {
            free(leftBuffer);
            free(rightBuffer);
            length_ = 0;
            capacity_ = 0;
            return *this;
        }

        for (size_t i = 0; i < pos; i++) {
            data_[i] = leftBuffer[i];
        }

        idx = pos;
        for (size_t i = 0; i < rightSize; i++) {
            data_[idx++] = rightBuffer[i];
        }

        data_[length_] = '\0';

        free(leftBuffer);
        free(rightBuffer);
    }

    return *this;
}

string& string::replace(size_t pos, size_t len, const string& str) {
    assert(pos <= length_);
    if (pos > length_) {
        return *this;
    }

    /* Self-replace: like self-insert, the in-place branch would copy the
       source forward over an overlapping destination.  Use a detached copy. */
    if (&str == this) {
        string tmp(str);
        return replace(pos, len, tmp);
    }

    // We need a larger buffer
    if (len > (length_ - pos)) {
        len = length_ - pos;
    }

    size_t newSize = length_ - len + str.length_;
    if (newSize > (capacity_ - 1)) {
        char* newData = alloc_string_buffer(newSize + 1);
        if (!newData) {
            return *this;
        }

        for (size_t i = 0; i < pos; i++) {
            newData[i] = data_[i];
        }

        size_t idx = 0;
        size_t endPos = pos + str.length_;
        for (size_t i = pos; i < endPos; i++) {
            newData[i] = str.data_[idx++];
        }

        size_t rightPos = pos + len;
        for (size_t i = endPos; i < newSize; i++) {
            newData[i] = data_[rightPos++];
        }

        length_ = newSize;
        capacity_ = newSize + 1;
        free(data_);
        data_ = newData;
        
    } else {
        size_t rightSize = length_ - pos - len;
        char* rightBuffer = rightSize ? (char*)malloc(rightSize) : nullptr;
        if (rightSize && !rightBuffer) {
            return *this;
        }

        size_t idx = 0;
        size_t startPos = pos + len;
        for (size_t i = startPos; i < length_; i++) {
            rightBuffer[idx++] = data_[i];
        }

        idx = 0;
        startPos = pos + str.length_;
        for (size_t i = pos; i < startPos; i++) {
            data_[i] = str.data_[idx++];
        }

        idx = 0;
        for (size_t i = startPos; i < newSize; i++) {
            data_[i] = rightBuffer[idx++];
        }

        length_ = newSize;
        free(rightBuffer);
    }

    data_[length_] = '\0';

    return *this;
}

string& string::replace(size_t pos, size_t len, const string& str, size_t subpos, size_t sublen) {
    return replace(pos, len, str.substr(subpos, sublen));
}

string& string::replace(size_t pos, size_t len, const char* s) {
    return replace(pos, len, string(s));
}

string& string::replace(size_t pos, size_t len, const char* s, size_t n) {
    return replace(pos, len, string(s, n));
}

string& string::replace(size_t pos, size_t len, size_t n, char c) {
    return replace(pos, len, string(n, c));
}

void string::swap(string& str) {
    char* tmpBuffer = data_;
    size_t tmpLength = length_;
    size_t tmpCapacity = capacity_;

    data_ = str.data_;
    length_ = str.length_;
    capacity_ = str.capacity_;
    str.data_ = tmpBuffer;
    str.length_ = tmpLength;
    str.capacity_ = tmpCapacity;
}

const char* string::c_str() const {
    return data_;
}

const char* string::data() const {
    return data_;
}

char* string::data() {
    return data_;
}

size_t string::copy(char* s, size_t len, size_t pos) {
    assert(pos <= length_);
    if (pos >= length_) {
        return 0;
    }
    /* Clamp by subtraction: pos + len can wrap for len near npos, which
       slipped past the endPos > length_ test and underflowed endPos - pos. */
    if (len > length_ - pos) {
        len = length_ - pos;
    }
    size_t endPos = pos + len;

    size_t idx = 0;
    for (size_t i = pos; i < endPos; i++) {
        s[idx++] = data_[i];
    }

    return idx;
}

string string::substr(size_t pos, size_t len) const {
    /* std: substr(pos) with pos == size() yields an empty string; only
     * pos > size() is out of range (would throw, but this embedded STL has
     * no exceptions, so clamp instead of aborting the process). */
    assert(pos <= length_);
    if (pos >= length_) {
        return "";
    }

    if (len == npos || len > length_ - pos) {
        len = length_ - pos;
    }

    /* Subtraction clamp above also covers the pos + len wrap that the old
       endPos > length_ test missed for len near npos. */
    size_t endPos = pos + len;

    size_t size = endPos - pos;
    string substring;
    substring.resize(size);

    size_t idx = 0;
    for (size_t i = pos; i < endPos; i++) {
        substring.data_[idx++] = data_[i];
    }

    substring.data_[substring.length_] = '\0';

    return substring;
}

size_t string::find(const string& str, size_t pos) const {
    if (str.length_ == 0) {
        /* std: the empty needle matches at pos only while pos <= size(). */
        return (pos <= length_) ? pos : npos;
    }

    if (str.length_ + pos > length_) {
        return npos;
    }

    if (pos == 0 && str.length_ == length_) {
        return (compare(str) == 0) ? 0 : npos;
    }

    // KMP algorithm as described at http://en.wikipedia.org/wiki/Knuth%E2%80%93Morris%E2%80%93Pratt_algorithm
    int* table = (int*)malloc(str.length_ * sizeof(int));
    if (!table) {
        for (size_t i = pos; i + str.length_ <= length_; i++) {
            size_t j = 0;
            while (j < str.length_ && data_[i + j] == str.data_[j]) {
                j++;
            }
            if (j == str.length_) {
                return i;
            }
        }
        return npos;
    }
    table[0] = -1;
    /* table has exactly str.length_ entries: a one-character needle has no
       slot 1, and writing it used to overflow the malloc block by one int
       on every find("x") call. */
    if (str.length_ > 1) {
        table[1] = 0;
    }

    // Table creation
    size_t position = 2;
    int cnd = 0;
    while (position < str.length_) {
        if (str[position - 1] == str[cnd]) {
            cnd += 1;
            table[position] = cnd;
            position += 1;
        } else if (cnd > 0) {
            cnd = table[cnd];
        } else {
            table[position] = 0;
            position += 1;
        }
    }

    // String matching
    size_t m = pos, i = 0;

    while (m + i < length_) {
        if (str[i] == data_[m + i]) {
            if (i == str.length_ - 1) {
                free(table);
                return m;
            }

            i += 1;
        } else {
            if (table[i] > -1) {
                m = m + i - table[i];
                i = table[i];
            } else {
                i = 0;
                m += 1;
            }
        }
    }

    free(table);
    return npos;
}

size_t string::find(const char* s, size_t pos) const {
    return find(string(s), pos);
}

size_t string::find(const char* s, size_t pos, size_t n) const {
    return find(string(s, n), pos);
}

size_t string::find(char c, size_t pos) const {
    if (pos >= length_) {
        return npos;
    }

    if (length_ == 0) {
        return npos;
    }

    for (size_t i = pos; i < length_; i++) {
        if (c == data_[i]) {
            return i;
        }
    }

    return npos;
}

size_t string::rfind(const string& str, size_t pos) const {
    // An empty needle matches at min(pos, size()), as the standard requires.
    if (str.length_ == 0) {
        return (pos < length_) ? pos : length_;
    }

    if (str.length_ > length_) {
        return npos;
    }

    // Last index at which str could still fit; pos only lowers it.
    size_t start = length_ - str.length_;
    if (pos < start) {
        start = pos;
    }

    for (size_t i = start; i != (size_t)-1; i--) {
        size_t j = 0;
        while (j < str.length_ && data_[i + j] == str.data_[j]) {
            j++;
        }
        if (j == str.length_) {
            return i;
        }
    }

    return npos;
}

size_t string::rfind(const char* s, size_t pos) const {
    return rfind(string(s), pos);
}

size_t string::rfind(const char* s, size_t pos, size_t n) const {
    return rfind(string(s, n), pos);
}

size_t string::rfind(char c, size_t pos) const {
    if (length_ == 0) {
        return npos;
    }

    size_t start = (pos == npos || pos >= length_) ? length_ - 1 : pos;
    for (size_t i = start; i != (size_t)-1; i--) {
        if (data_[i] == c) {
            return i;
        }
    }

    return npos;
}

size_t string::find_first_of(const string& str, size_t pos) const {
    if (pos >= length_ || str.length_ == 0) {
        return npos;
    }

    for (size_t i = pos; i < length_; i++) {
        for (size_t j = 0; j < str.length_; j++) {
            if (data_[i] == str.data_[j]) {
                return i;
            }
        }
    }

    return npos;
}

size_t string::find_first_of(const char* s, size_t pos) const {
    return find_first_of(string(s), pos);
}

size_t string::find_first_of(const char* s, size_t pos, size_t n) const {
    return find_first_of(string(s, n), pos);
}

size_t string::find_first_of(char c, size_t pos) const {
    return find(c, pos);
}

size_t string::find_last_of(const string& str, size_t pos) const {
    if (length_ == 0) {
        return npos;
    }
    size_t start_pos = (pos == npos || pos >= length_) ? length_ - 1 : pos;
    for (size_t i = start_pos; i != (size_t)-1; i--) {
        for (size_t j = 0; j < str.length_; j++) {
            if (data_[i] == str.data_[j]) {
                return i;
            }
        }
    }
    return npos;
}

size_t string::find_last_of(const char* s, size_t pos) const {
    return find_last_of(string(s), pos);
}

size_t string::find_last_of(const char* s, size_t pos, size_t n) const {
    return find_last_of(string(s, n), pos);
}

size_t string::find_last_of(char c, size_t pos) const {
    if (length_ == 0) {
        return npos;
    }
    size_t start_pos = (pos == npos || pos >= length_) ? length_ - 1 : pos;
    for (size_t i = start_pos; i != (size_t)-1; i--) {
        if (data_[i] == c) {
            return i;
        }
    }
    return npos;
}

size_t string::find_first_not_of(const string& str, size_t pos) const {
    if (pos >= length_) {
        return npos;
    }
    for (size_t i = pos; i < length_; i++) {
        bool found = false;
        for (size_t j = 0; j < str.length_; j++) {
            if (data_[i] == str.data_[j]) {
                found = true;
                break;
            }
        }
        if (!found) {
            return i;
        }
    }
    return npos;
}

size_t string::find_first_not_of(const char* s, size_t pos) const {
    return find_first_not_of(string(s), pos);
}

size_t string::find_first_not_of(const char* s, size_t pos, size_t n) const {
    return find_first_not_of(string(s, n), pos);
}

size_t string::find_first_not_of(char c, size_t pos) const {
    if (pos >= length_) {
        return npos;
    }
    for (size_t i = pos; i < length_; i++) {
        if (data_[i] != c) {
            return i;
        }
    }
    return npos;
}

size_t string::find_last_not_of(const string& str, size_t pos) const {
    if (length_ == 0) {
        return npos;
    }
    size_t end_pos = (pos == npos || pos >= length_) ? length_ - 1 : pos;
    for (size_t i = end_pos; i != (size_t)-1; i--) {
        bool found = false;
        for (size_t j = 0; j < str.length_; j++) {
            if (data_[i] == str.data_[j]) {
                found = true;
                break;
            }
        }
        if (!found) {
            return i;
        }
    }
    return npos;
}

size_t string::find_last_not_of(const char* s, size_t pos) const {
    return find_last_not_of(string(s), pos);
}

size_t string::find_last_not_of(const char* s, size_t pos, size_t n) const {
    return find_last_not_of(string(s, n), pos);
}

size_t string::find_last_not_of(char c, size_t pos) const {
    if (length_ == 0) {
        return npos;
    }
    size_t end_pos = (pos == npos || pos >= length_) ? length_ - 1 : pos;
    for (size_t i = end_pos; i != (size_t)-1; i--) {
        if (data_[i] != c) {
            return i;
        }
    }
    return npos;
}

// Iterator methods
string::iterator string::begin() {
    return data_;
}

string::const_iterator string::begin() const {
    return data_;
}

string::iterator string::end() {
    return data_ + length_;
}

string::const_iterator string::end() const {
    return data_ + length_;
}

// Erase with iterators
string::iterator string::erase(iterator p) {
    size_t pos = p - data_;
    erase(pos, 1);
    return data_ + pos;
}

string::iterator string::erase(iterator first, iterator last) {
    size_t pos = first - data_;
    size_t len = last - first;
    erase(pos, len);
    return data_ + pos;
}

/* Lexicographic, exactly as char_traits<char>::compare is: walk the common prefix
   and only fall back to the lengths when one string is a prefix of the other.  The
   previous version tested the lengths first,

       if (length_ < str.length_) return -1;

   which made "pear" (4) sort before "apple" (5).  Equality happened to survive it
   - compare() returns 0 only when the lengths match and every character does - so
   operator== and the containers' find() looked fine, and the bug only showed up
   wherever the ordering matters: std::set<std::string>, std::map<std::string, ...>,
   std::sort over a vector of strings.  std::set<std::string>{"pear","apple",
   "quince"}.begin() pointed at "pear".

   The characters are compared as unsigned char, which is what memcmp does and what
   libstdc++ does.  It matters here more than usual because EwokOS is built for
   several targets where char's signedness differs - unsigned on aarch64 and arm,
   signed on x86 - so without the cast the same two strings would order differently
   depending on which machine the OS was built for. */
int string::compare(const string& str) const {
    size_t n = length_ < str.length_ ? length_ : str.length_;
    for (size_t i = 0; i < n; i++) {
        unsigned char a = (unsigned char)data_[i];
        unsigned char b = (unsigned char)str.data_[i];
        if (a != b) {
            return a < b ? -1 : 1;
        }
    }

    if (length_ < str.length_) {
        return -1;
    } else if (length_ > str.length_) {
        return 1;
    }

    return 0;
}

int string::compare(size_t pos, size_t len, const string& str) const {
    return substr(pos, len).compare(str);
}

int string::compare(size_t pos, size_t len, const string& str, size_t subpos, size_t sublen) const {
    return compare(pos, len, str.substr(subpos, sublen));
}

int string::compare(const char* s) const {
    return compare(string(s));
}

int string::compare(size_t pos, size_t len, const char* s) const {
    return substr(pos, len).compare(s);
}

int string::compare(size_t pos, size_t len, const char* s, size_t n) const {
    return substr(pos, len).compare(string(s, n));
}

string operator+(const string& lhs, const string& rhs) {
    size_t newSize = lhs.length_ + rhs.length_;

    string result;
    result.reserve(newSize);
    /* reserve() fails silently on OOM; writing into the 1-byte empty
       buffer would overflow the heap.  Return an empty string instead. */
    if (result.capacity_ < newSize + 1) {
        return string();
    }

    for (size_t i = 0; i < lhs.length_; i++) {
        result.data_[i] = lhs.data_[i];
    }

    size_t idx = 0;
    for (size_t i = lhs.length_; i < newSize; i++) {
        result.data_[i] = rhs.data_[idx++];
    }
    result.data_[newSize] = '\0';
    result.length_ = newSize;

    return result;
}

string operator+(const string& lhs, const char* rhs) {
    return lhs + string(rhs);
}

string operator+(const char* lhs, const string& rhs) {
    return string(lhs) + rhs;
}

string operator+(const string& lhs, char rhs) {
    size_t newSize = lhs.length_ + 1;

    string result;
    result.reserve(newSize);
    if (result.capacity_ < newSize + 1) {
        return string();
    }

    for (size_t i = 0; i < lhs.length_; i++) {
        result.data_[i] = lhs.data_[i];
    }
    result.data_[lhs.length_] = rhs;
    result.data_[newSize] = '\0';
    result.length_ = newSize;

    return result;
}

string operator+(char lhs, const string& rhs) {
    size_t newSize = rhs.length_ + 1;

    string result;
    result.reserve(newSize);
    if (result.capacity_ < newSize + 1) {
        return string();
    }

    result.data_[0] = lhs;
    for (size_t i = 0; i < rhs.length_; i++) {
        result.data_[i + 1] = rhs.data_[i];
    }

    result.data_[newSize] = '\0';
    result.length_ = newSize;

    return result;
}

bool operator==(const string& lhs, const string& rhs) {
    return lhs.compare(rhs) == 0;
}

bool operator==(const string& lhs, const char* rhs) {
    return lhs.compare(rhs) == 0;
}

bool operator==(const char* lhs, const string& rhs) {
    return rhs.compare(lhs) == 0;
}

bool operator!=(const string& lhs, const string& rhs) {
    return lhs.compare(rhs) != 0;
}

bool operator!=(const string& lhs, const char* rhs) {
    return lhs.compare(rhs) != 0;
}

bool operator!=(const char* lhs, const string& rhs) {
    return rhs.compare(lhs) != 0;
}

bool operator<(const string& lhs, const string& rhs) {
    return lhs.compare(rhs) < 0;
}

bool operator<(const string& lhs, const char* rhs) {
    return lhs.compare(rhs) < 0;
}

bool operator<(const char* lhs, const string& rhs) {
    return rhs.compare(lhs) > 0;
}

bool operator<=(const string& lhs, const string& rhs) {
    return lhs.compare(rhs) <= 0;
}

bool operator<=(const string& lhs, const char* rhs) {
    return lhs.compare(rhs) <= 0;
}

bool operator<=(const char* lhs, const string& rhs) {
    return rhs.compare(lhs)>= 0;
}

bool operator>(const string& lhs, const string& rhs) {
    return lhs.compare(rhs) > 0;
}

bool operator>(const string& lhs, const char* rhs) {
    return lhs.compare(rhs) > 0;
}

bool operator>(const char* lhs, const string& rhs) {
    return rhs.compare(lhs) < 0;
}

bool operator>=(const string& lhs, const string& rhs) {
    return lhs.compare(rhs) >= 0;
}

bool operator>=(const string& lhs, const char* rhs) {
    return lhs.compare(rhs) >= 0;
}

bool operator>=(const char* lhs, const string& rhs) {
    return rhs.compare(lhs) <= 0;
}

// starts_with and ends_with implementations
bool string::starts_with(const string& str) const {
    if (str.length_ > length_) {
        return false;
    }
    for (size_t i = 0; i < str.length_; i++) {
        if (data_[i] != str.data_[i]) {
            return false;
        }
    }
    return true;
}

bool string::starts_with(const char* s) const {
    return starts_with(string(s));
}

bool string::starts_with(char c) const {
    return length_ > 0 && data_[0] == c;
}

bool string::ends_with(const string& str) const {
    if (str.length_ > length_) {
        return false;
    }
    size_t offset = length_ - str.length_;
    for (size_t i = 0; i < str.length_; i++) {
        if (data_[offset + i] != str.data_[i]) {
            return false;
        }
    }
    return true;
}

bool string::ends_with(const char* s) const {
    return ends_with(string(s));
}

bool string::ends_with(char c) const {
    return length_ > 0 && data_[length_ - 1] == c;
}

}
