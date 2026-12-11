// The game's issue_upload.cpp loads libcurl with dlopen to send F9 reports. The
// Wii U has neither, so the port builds this instead: reports are never sent.
#include "issue_upload.h"

IssueUpload::~IssueUpload() {}
void IssueUpload::send(const std::string &, const std::string &) {}
void IssueUpload::resendPending(const std::string &) {}
bool IssueUpload::poll(Result &) { return false; }
bool IssueUpload::busy() { return false; }
void IssueUpload::run() {}
IssueUpload::Result IssueUpload::upload(const Job &) { return Result{}; }
