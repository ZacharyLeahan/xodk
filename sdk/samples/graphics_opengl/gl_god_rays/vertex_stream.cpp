// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The vertex stream (vertex_stream.hpp): batches follow each other in the buffer; at its end it is renamed, so that the
// draws still queued keep theirs.

#include "vertex_stream.hpp"

#include <GL/glext.h>

namespace god_rays {

namespace {

constexpr GLsizeiptr STREAM_BYTES = 256 * 1024;  // about seven frames

GLsizeiptr GetBatchBytes(size_t count)
{
    return static_cast<GLsizeiptr>(count * sizeof(StreamVertex));
}

}  // namespace

bool CreateVertexStream(VertexStream &stream)
{
    glGenBuffers(1, &stream.buffer);
    glBindBuffer(GL_ARRAY_BUFFER, stream.buffer);
    glBufferData(GL_ARRAY_BUFFER, STREAM_BYTES, nullptr, GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return glGetError() == GL_NO_ERROR;
}

StreamVertex *MapVertices(VertexStream &stream, size_t count)
{
    GLsizeiptr bytes = GetBatchBytes(count);
    GLbitfield access = GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT;
    if (stream.offset + bytes > STREAM_BYTES) {
        stream.offset = 0;
        access = GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT;
    }
    glBindBuffer(GL_ARRAY_BUFFER, stream.buffer);
    auto *vertices = static_cast<StreamVertex *>(glMapBufferRange(GL_ARRAY_BUFFER, stream.offset, bytes, access));
    if (vertices == nullptr)
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    return vertices;
}

void DrawStreamQuads(VertexStream &stream, size_t count)
{
    glUnmapBuffer(GL_ARRAY_BUFFER);
    auto getPointer = [&](size_t member) {
        return reinterpret_cast<const void *>(static_cast<size_t>(stream.offset) + member);
    };
    glVertexPointer(3, GL_FLOAT, sizeof(StreamVertex), getPointer(offsetof(StreamVertex, position)));
    glTexCoordPointer(2, GL_FLOAT, sizeof(StreamVertex), getPointer(offsetof(StreamVertex, texture)));
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(StreamVertex), getPointer(offsetof(StreamVertex, color)));
    for (GLenum array : {GL_VERTEX_ARRAY, GL_TEXTURE_COORD_ARRAY, GL_COLOR_ARRAY})
        glEnableClientState(array);
    glDrawArrays(GL_QUADS, 0, static_cast<GLsizei>(count));
    for (GLenum array : {GL_VERTEX_ARRAY, GL_TEXTURE_COORD_ARRAY, GL_COLOR_ARRAY})
        glDisableClientState(array);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    // The next batch starts on a multiple of 128 bytes.
    stream.offset += (GetBatchBytes(count) + 127) & ~GLintptr{127};
}

}  // namespace god_rays
