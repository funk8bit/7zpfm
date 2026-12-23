// Password retry policy shared by both frontends (port/abi/archive/zpfm_password_retry.h).
#include "../../abi/archive/zpfm_password_retry.h"
#include "password_retry.hpp"
#include "exception_barrier.hpp"
#include <new>

extern "C" int64_t zpf_password_retry_abi_version(void) {
  return ZPF_PASSWORD_RETRY_ABI_VERSION;
}

extern "C" int64_t zpf_password_run(const ZpfmReadCallbacks *callbacks, ZpfPasswordAttemptFn attempt,
                                    void *user, int64_t *prompts) {
  if (prompts)
    *prompts = 0;
  if (!attempt || (callbacks && callbacks->struct_size != sizeof(*callbacks)))
    return ZPFM_ERR_INVALID_ARG;
  ZpfmUpdateCallbacks original{
      sizeof(original), {sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr}, nullptr};
  if (callbacks)
    original.read = *callbacks;
  zpf::PasswordRetry pw{&original, "", false};
  const ZpfmReadCallbacks asking{sizeof(asking), &pw, zpf::PasswordRetry::progress,
                                 original.read.password ? zpf::PasswordRetry::password : nullptr};
  int64_t final = 0;
  const int64_t r = zpf::entry([&]() -> int64_t { return attempt(user, &asking, &final); });
  if (prompts)
    *prompts = pw.prompts;
  if (r == ZPFM_OK)
    return r;
  // A cancel stays a cancel, and a question that failed keeps its reason.
  return final && !pw.stopped ? r : pw.openResult(r);
}

extern "C" int64_t zpf_password_question_kind(void) {
  return zpf::password_question_kind();
}

namespace {
// Upstream's Read_ShowPassword and Save_ShowPassword (ZipRegistry.cpp).
const char *const kShowPassword = "Extraction/ShowPassword";
} // namespace

extern "C" int64_t zpf_password_show_load(int64_t kind, int64_t (*get)(const char *, int64_t, ZpfmSetting *,
                                                                       char *, int64_t)) {
  if ((kind != ZPF_PASSWORD_QUESTION_READ && kind != ZPF_PASSWORD_QUESTION_UPDATE) || !get)
    return ZPFM_ERR_INVALID_ARG;
  if (kind == ZPF_PASSWORD_QUESTION_UPDATE)
    return 0;
  ZpfmSetting setting{};
  const int64_t r = get(kShowPassword, ZPFM_SETTING_BOOL, &setting, nullptr, 0);
  if (r == ZPFM_ERR_NO_MEM)
    return r;
  return r == ZPFM_OK && setting.number ? 1 : 0;
}

extern "C" int64_t zpf_password_show_save(int64_t kind, int64_t was, int64_t shown,
                                          int64_t (*set)(const char *, int64_t, const ZpfmSetting *)) {
  if ((kind != ZPF_PASSWORD_QUESTION_READ && kind != ZPF_PASSWORD_QUESTION_UPDATE) || !set ||
      (was != 0 && was != 1) || (shown != 0 && shown != 1))
    return ZPFM_ERR_INVALID_ARG;
  if (kind == ZPF_PASSWORD_QUESTION_UPDATE || was == shown)
    return ZPFM_OK;
  ZpfmSetting setting{};
  setting.number = shown;
  return set(kShowPassword, ZPFM_SETTING_BOOL, &setting);
}
