/*
 * Copyright 2024, The ChromiumOS Authors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * bert_collector collects ACPI BERT table and data if it exists and sends it to
 * DropBoxManager. The BERT table is only created when there is a critical error
 * detected by the BIOS during boot.
 *
 * This implementation was adapted for Android from the ChromOS version:
 * https://source.chromium.org/chromiumos/chromiumos/codesearch/+/main:src/platform2/crash-reporter/bert_collector.cc
 */

#include "bert_collector.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <android/os/DropBoxManager.h>
#include <brillo/data_encoding.h>
#include <regex>

#if defined(__BIG_ENDIAN__) ||                                                 \
    (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#error "bert_collector does not support big endian"
#endif

namespace bert_collector {

constexpr ErrorType PROCESSOR_GENERIC_ERROR_TYPE = {
    0xAD, 0xCC, 0x76, 0x98, 0xB4, 0x47, 0xdb, 0x4b,
    0xB6, 0x5E, 0x16, 0xF1, 0x93, 0xC4, 0xF3, 0xDB};
constexpr ErrorType PROCESSOR_INTEL_ERROR_TYPE = {
    0xB0, 0xA0, 0x3E, 0xDC, 0x44, 0xA1, 0x97, 0x47,
    0xB9, 0x5B, 0x53, 0xFA, 0x24, 0x2B, 0x6E, 0x1D};
constexpr ErrorType PROCESSOR_ARM_ERROR_TYPE = {
    0x16, 0x3D, 0x9E, 0xE1, 0x11, 0xBC, 0xE4, 0x11,
    0x9C, 0xAA, 0xC2, 0x05, 0x1D, 0x5D, 0x46, 0xB0};
constexpr ErrorType MEMORY_ERROR_TYPE = {0x14, 0x11, 0xBC, 0xA5, 0x64, 0x6F,
                                         0xDE, 0x4E, 0xB8, 0x63, 0x3E, 0x83,
                                         0xED, 0x7C, 0x83, 0xB1};
constexpr ErrorType PCIE_ERROR_TYPE = {0x54, 0xE9, 0x95, 0xD9, 0xC1, 0xBB,
                                       0x0F, 0x43, 0xAD, 0x91, 0xB4, 0x4D,
                                       0xCB, 0x3C, 0x6F, 0x35};
constexpr ErrorType FIRMWARE_ERROR_TYPE = {0x96, 0x2A, 0x21, 0x81, 0xED, 0x09,
                                           0x96, 0x49, 0x94, 0x71, 0x8D, 0x72,
                                           0x9C, 0x8E, 0x69, 0xED};
constexpr ErrorType PCI_ERROR_TYPE = {0x63, 0x39, 0x75, 0xC5, 0x84, 0x3B,
                                      0x95, 0x40, 0xBF, 0x78, 0xED, 0xDA,
                                      0xD3, 0xF9, 0xC9, 0xDD};
constexpr ErrorType PCI_COMPONENT_ERROR_TYPE = {
    0x85, 0x46, 0x5E, 0xEB, 0x66, 0xCA, 0x69, 0x47,
    0xB6, 0xA2, 0x26, 0x06, 0x8B, 0x00, 0x13, 0x26};
constexpr ErrorType DMAR_GENERIC_ERROR_TYPE = {
    0xF7, 0xFE, 0x51, 0x5B, 0x9D, 0xC7, 0x34, 0x44,
    0x8F, 0x1B, 0xAA, 0x62, 0xDE, 0x3E, 0x2C, 0x64};
constexpr ErrorType INTEL_VT_ERROR_TYPE = {0x37, 0x1D, 0x76, 0x71, 0xB2, 0x32,
                                           0xcd, 0x45, 0xA7, 0xD0, 0xB0, 0xFE,
                                           0xDD, 0x93, 0xE8, 0xCF};
constexpr ErrorType IOMMU_ERROR_TYPE = {0xE1, 0x84, 0x6F, 0x03, 0x37, 0x7F,
                                        0x8c, 0x42, 0xA7, 0x9E, 0x57, 0x5F,
                                        0xDF, 0xAA, 0x84, 0xEC};

static std::string match_error_type(ErrorType error_type) {

  if (memcmp(error_type, PROCESSOR_GENERIC_ERROR_TYPE, sizeof(ErrorType)) ==
      0) {
    return "processor_generic";
  }
  if (memcmp(error_type, PROCESSOR_INTEL_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "processor_intel";
  }
  if (memcmp(error_type, PROCESSOR_ARM_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "processor_arm";
  }
  if (memcmp(error_type, MEMORY_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "memory";
  }
  if (memcmp(error_type, PCIE_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "pcie";
  }
  if (memcmp(error_type, FIRMWARE_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "firmware";
  }
  if (memcmp(error_type, PCI_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "pci";
  }
  if (memcmp(error_type, PCI_COMPONENT_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "pci_component";
  }
  if (memcmp(error_type, DMAR_GENERIC_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "dmar_generic";
  }
  if (memcmp(error_type, INTEL_VT_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "intel_vt";
  }
  if (memcmp(error_type, IOMMU_ERROR_TYPE, sizeof(ErrorType)) == 0) {
    return "iommu";
  }

  return "unknown";
}

static std::string decode_error_types(std::string &bert_data_contents) {

  std::string ret = "";

  if (bert_data_contents.length() <=
      sizeof(GenericErrorBlock) + sizeof(ErrorHeader)) {

    LOG(ERROR) << "BERT data was shorter than expected";
    return "";
  }

  // Skip over generic error block
  int index = sizeof(GenericErrorBlock);

  ErrorHeader error;
  // Read in all available errors
  while (index + sizeof(ErrorHeader) <= bert_data_contents.length()) {

    memcpy(&error, bert_data_contents.data() + index, sizeof(ErrorHeader));

    ret += match_error_type(error.error_type) + ",";

    index += sizeof(ErrorHeader) + error.error_data_length;
  }

  return ret;
}

// Validate BERT table signature, length and region length.
static bool BertCheckTable(const struct acpi_table_bert &bert_table) {
  if (memcmp(bert_table.signature, ACPI_SIG_BERT, ACPI_NAME_SIZE) != 0)
    return false;
  if (bert_table.length != sizeof(struct acpi_table_bert))
    return false;
  if (bert_table.region_length != 0 &&
      bert_table.region_length < ACPI_BERT_REGION_STRUCT_SIZE)
    return false;

  return true;
}

// Read BERT table and data files.
static bool BertRead(const std::filesystem::path &bert_table_path,
                     const std::filesystem::path &bert_data_path,
                     struct acpi_table_bert &bert_table,
                     std::string &bert_table_contents,
                     std::string &bert_data_contents) {
  // Read BERT table file.
  if (!android::base::ReadFileToString(bert_table_path, &bert_table_contents)) {
    LOG(ERROR) << "Failed to read BERT table at " << bert_table_path;
    return false;
  }
  if (bert_table_contents.length() != sizeof(bert_table)) {
    LOG(ERROR) << std::format("BERT table length is {}, expected {}",
                              bert_table_contents.length(), sizeof(bert_table));
    return false;
  }
  memcpy(&bert_table, bert_table_contents.data(), sizeof(bert_table));

  if (!BertCheckTable(bert_table)) {
    LOG(ERROR) << "Bad data in BERT table";
    return false;
  }

  // Read BERT data file.
  if (!android::base::ReadFileToString(bert_data_path, &bert_data_contents)) {
    LOG(ERROR) << "Failed to read BERT data at " << bert_data_path;
    return false;
  }

  return true;
}

// Default value for unknown header values
const std::string kUnknown = "UNKNOWN";

static std::string FormatHeaderLine(const std::string &key,
                                    const std::string &value) {
  return android::base::Trim(key) + ": " + android::base::Trim(value) + "\n";
}

static std::string GetOnePropertyHeader(const std::string &header_key,
                                        const std::string &property_name) {
  return FormatHeaderLine(header_key,
                          android::base::GetProperty(property_name, kUnknown));
};

static std::string GetReportHeader() {
  std::string ret = GetOnePropertyHeader("Build", "ro.build.fingerprint");
  ret += GetOnePropertyHeader("Hardware", "ro.product.device");
  ret += GetOnePropertyHeader("Revision", "ro.revision");
  ret += FormatHeaderLine("Subsystem", kSubsystem);

  std::string version;
  if (!android::base::ReadFileToString("/proc/version", &version))
    version = kUnknown;
  ret += FormatHeaderLine("Kernel", version);
  ret += "\n"; // report header ends with extra newline
  return ret;
}

const std::string kDelimiterPrefix = "===";
const std::string kDelimiterSuffix = "===";
const std::string kEscapedDelimiterPrefix = "====";

static std::string EscapeDelmiter(const std::string &text) {
  std::regex re("^" + kDelimiterPrefix, std::regex::multiline);
  return std::regex_replace(text, re, kEscapedDelimiterPrefix);
}

static void AppendReportEntry(std::string &report, const std::string &name,
                              const std::string &value) {
  report += std::format("{}{}{}\n", kDelimiterPrefix, name, kDelimiterSuffix);
  report += std::format("{}\n", EscapeDelmiter(value));
}

bool CollectReport(std::string &report,
                   const std::filesystem::path &bert_table_path,
                   const std::filesystem::path &bert_data_path) {
  if (!std::filesystem::exists(bert_table_path)) {
    LOG(INFO) << "No BERT table found";
    return false;
  }

  if (!std::filesystem::exists(bert_data_path)) {
    LOG(ERROR) << "BERT data missing";
    return false;
  }

  LOG(INFO) << "BERT error from previous boot (handling)";

  report = GetReportHeader();

  std::string bert_table_contents;
  std::string bert_data_contents;
  struct acpi_table_bert bert_table;
  if (!BertRead(bert_table_path, bert_data_path, bert_table,
                bert_table_contents, bert_data_contents)) {
    return false;
  }

  report += FormatHeaderLine("BertErrorTypes",
                             decode_error_types(bert_data_contents));

  const std::string bert_table_contents_encoded =
      brillo::data_encoding::Base64Encode(bert_table_contents);
  AppendReportEntry(report, bert_table_path, bert_table_contents_encoded);

  const std::string bert_data_contents_encoded =
      brillo::data_encoding::Base64Encode(bert_data_contents);
  AppendReportEntry(report, bert_data_path, bert_data_contents_encoded);

  return true;
}

bool DumpReport(const std::string &report, const android::String16 tag) {
  android::sp<android::os::DropBoxManager> dropbox(
      new android::os::DropBoxManager());
  android::binder::Status status = dropbox->addText(tag, report);
  if (!status.isOk()) {
    LOG(ERROR) << "Failed to write " << tag
               << " to DropBox: " << status.exceptionMessage();
    return false;
  }
  LOG(INFO) << tag << " sent to DropBox";

  return true;
}

} // namespace bert_collector
