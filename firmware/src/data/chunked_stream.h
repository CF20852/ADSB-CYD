#pragma once
#include <Arduino.h>

// Wraps an HTTP response body stream and removes HTTP/1.1 "chunked"
// transfer-encoding framing, so the body can be parsed incrementally
// (e.g. with ArduinoJson) without buffering the whole response.
// With chunked=false it simply passes bytes through.
class ChunkedStream : public Stream {
public:
    ChunkedStream(Stream &src, bool chunked, uint32_t timeout_ms = 10000)
        : _src(src), _chunked(chunked), _line_timeout(timeout_ms) {
        setTimeout(timeout_ms);
    }

    int available() override {
        if (!_chunked) return _src.available();
        if (_eof) return 0;
        if (_remaining == 0) {
            if (_src.available() == 0) return 0;  // don't block here
            if (!next_chunk()) return 0;
        }
        int a = _src.available();
        return a < (int)_remaining ? a : (int)_remaining;
    }

    int read() override {
        if (!_chunked) return _src.read();
        if (!ensure_data()) return -1;
        int c = _src.read();
        if (c >= 0) _remaining--;
        return c;
    }

    int peek() override {
        if (!_chunked) return _src.peek();
        if (!ensure_data()) return -1;
        return _src.peek();
    }

    size_t write(uint8_t) override { return 0; }
    void flush() {}

    bool eof() const { return _eof; }

private:
    Stream &_src;
    bool _chunked;
    uint32_t _line_timeout;
    uint32_t _remaining = 0;
    bool _first = true;
    bool _eof = false;

    bool ensure_data() {
        if (_eof) return false;
        if (_remaining > 0) return true;
        return next_chunk();
    }

    // Blocking read of one byte from the underlying stream, with timeout
    int src_read_timed() {
        uint32_t start = millis();
        do {
            int c = _src.read();
            if (c >= 0) return c;
            delay(1);
        } while (millis() - start < _line_timeout);
        return -1;
    }

    // Reads the next chunk-size line. Returns false at the final 0-size
    // chunk or on error/timeout.
    bool next_chunk() {
        // Every chunk after the first is preceded by the CRLF that ends the
        // previous chunk's data.
        if (!_first) {
            int c = src_read_timed();
            if (c == '\r') c = src_read_timed();
            if (c != '\n') { _eof = true; return false; }
        }
        _first = false;

        // Size line: hex digits, optional ";extension", CRLF
        uint32_t size = 0;
        bool got_digit = false, in_ext = false;
        while (true) {
            int c = src_read_timed();
            if (c < 0) { _eof = true; return false; }
            if (c == '\n') break;
            if (c == '\r' || in_ext) continue;
            if (c == ';') { in_ext = true; continue; }
            int v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            else continue;  // tolerate stray whitespace
            size = (size << 4) | (uint32_t)v;
            got_digit = true;
        }
        if (!got_digit || size == 0) { _eof = true; return false; }
        _remaining = size;
        return true;
    }
};
