// Copyright (c) 2026 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "quiche/quic/tools/quic_trace_file_writer.h"

#include <fcntl.h>
#include <stdlib.h>

#include <cerrno>
#include <cstring>
#include <utility>

#include "absl/strings/str_cat.h"
#include "quiche/common/platform/api/quiche_file_utils.h"
#include "quiche/quic/core/crypto/quic_random.h"
#include "quiche/quic/platform/api/quic_logging.h"

#ifdef _WIN32
#include <io.h>
#include <sys/stat.h>
#else
#include <unistd.h>
#endif

namespace quic {

namespace {

int CreateTraceFile(std::string* path) {
#ifdef _WIN32
  constexpr char kSuffixCharacters[] =
      "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  const size_t suffix_offset = path->find("XXXXXX");
  for (int attempt = 0; attempt < 100; ++attempt) {
    uint64_t random = QuicRandom::GetInstance()->InsecureRandUint64();
    for (size_t i = 0; i < 6; ++i) {
      (*path)[suffix_offset + i] = kSuffixCharacters[random % 62];
      random /= 62;
    }
    const int fd =
        _open(path->c_str(), _O_CREAT | _O_EXCL | _O_BINARY | _O_WRONLY,
              _S_IREAD | _S_IWRITE);
    if (fd >= 0 || errno != EEXIST) {
      return fd;
    }
  }
  errno = EEXIST;
  return -1;
#else
  return mkstemps(path->data(), /*suffixlen=*/3);
#endif
}

int CloseTraceFile(int fd) {
#ifdef _WIN32
  return _close(fd);
#else
  return close(fd);
#endif
}

int RemoveTraceFile(const char* path) {
#ifdef _WIN32
  return _unlink(path);
#else
  return unlink(path);
#endif
}

}  // namespace

QuicTraceFileWriter::QuicTraceFileWriter(QuicConnection* connection,
                                         std::string output_dir,
                                         QuicTraceLevel level)
    : QuicTraceVisitor(connection, level),
      connection_(connection),
      path_template_(quiche::JoinPath(
          output_dir,
          absl::StrCat(connection->perspective() == Perspective::IS_CLIENT
                           ? "client-"
                           : "server-",
                       connection->connection_id().ToString(), "-XXXXXX.pb"))) {
  connection_->set_debug_visitor(this);
}

QuicTraceFileWriter::~QuicTraceFileWriter() { Flush(); }

void QuicTraceFileWriter::OnConnectionClosed(
    const QuicConnectionCloseFrame& /*frame*/,
    ConnectionCloseSource /*source*/) {
  Write();
}

bool QuicTraceFileWriter::Flush() {
  const bool success = Write();
  if (connection_ != nullptr) {
    connection_->set_debug_visitor(nullptr);
    connection_ = nullptr;
  }
  return success;
}

bool QuicTraceFileWriter::Write() {
  if (write_attempted_) {
    return write_succeeded_;
  }
  write_attempted_ = true;

  std::string path = path_template_;
  const int file_descriptor = CreateTraceFile(&path);
  if (file_descriptor < 0) {
    const int error = errno;
    QUIC_LOG(ERROR) << "Failed to create QUIC trace file in " << path_template_
                    << ": errno " << error << " (" << std::strerror(error)
                    << ")";
    return false;
  }

  const bool serialized = trace()->SerializeToFileDescriptor(file_descriptor);
  const int close_result = CloseTraceFile(file_descriptor);
  const int close_error = close_result == 0 ? 0 : errno;
  write_succeeded_ = serialized && close_result == 0;
  if (!serialized) {
    QUIC_LOG(ERROR) << "Failed to serialize QUIC trace to " << path;
  }
  if (close_result != 0) {
    QUIC_LOG(ERROR) << "Failed to close QUIC trace file " << path << ": errno "
                    << close_error << " (" << std::strerror(close_error) << ")";
  }
  if (!write_succeeded_ && RemoveTraceFile(path.c_str()) != 0) {
    const int error = errno;
    QUIC_LOG(ERROR) << "Failed to remove incomplete QUIC trace " << path
                    << ": errno " << error << " (" << std::strerror(error)
                    << ")";
  }
  return write_succeeded_;
}

}  // namespace quic
