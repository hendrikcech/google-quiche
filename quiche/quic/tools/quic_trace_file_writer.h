// Copyright (c) 2026 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef QUICHE_QUIC_TOOLS_QUIC_TRACE_FILE_WRITER_H_
#define QUICHE_QUIC_TOOLS_QUIC_TRACE_FILE_WRITER_H_

#include <string>

#include "quiche/quic/core/quic_connection.h"
#include "quiche/quic/core/quic_trace_visitor.h"

namespace quic {

// Writes one connection trace to a binary protobuf when the connection closes
// or its owner is destroyed.
class QuicTraceFileWriter : public QuicTraceVisitor {
 public:
  QuicTraceFileWriter(QuicConnection* connection, std::string output_dir,
                      QuicTraceLevel level);
  QuicTraceFileWriter(const QuicTraceFileWriter&) = delete;
  QuicTraceFileWriter& operator=(const QuicTraceFileWriter&) = delete;
  ~QuicTraceFileWriter() override;

  void OnConnectionClosed(const QuicConnectionCloseFrame& frame,
                          ConnectionCloseSource source) override;

  bool Flush();

 private:
  bool Write();

  QuicConnection* connection_;
  const std::string path_template_;
  bool write_attempted_ = false;
  bool write_succeeded_ = false;
};

}  // namespace quic

#endif  // QUICHE_QUIC_TOOLS_QUIC_TRACE_FILE_WRITER_H_
