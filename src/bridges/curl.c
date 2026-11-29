#include <curl/curl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#include "files.h"
#include "objects.h"
#include "win32.h"

// curl is only used to upload the game's logs: system libcurl, handles as numbers, guest paths
// mapped. the system trust store replaces the game's ca bundle
typedef struct Form {
    curl_mime *mime;
    uint32_t *parts;
    size_t count;
} Form;

static void *pointer(uint32_t va) { return va ? (void *)GUEST(va) : NULL; }

CDECL(curl, curl_easy_init) { return win32_object_number(curl_easy_init()); }

CDECL(curl, curl_easy_cleanup, uint32_t handle)
{
    curl_easy_cleanup(win32_object(handle));
    win32_object_forget(handle);
    return 0;
}

CDECL(curl, curl_mime_init, uint32_t handle)
{
    curl_mime *mime = curl_mime_init(win32_object(handle));

    if (!mime)
        return 0;

    Form *form = calloc(1, sizeof *form);
    form->mime = mime;
    return win32_object_number(form);
}

CDECL(curl, curl_mime_addpart, uint32_t number)
{
    Form *form = win32_object(number);
    curl_mimepart *part = form ? curl_mime_addpart(form->mime) : NULL;

    if (!part)
        return 0;

    form->parts = realloc(form->parts, (form->count + 1) * sizeof *form->parts);
    return form->parts[form->count++] = win32_object_number(part);
}

CDECL(curl, curl_mime_free, uint32_t number)
{
    Form *form = win32_object(number);

    if (!form)
        return 0;

    for (size_t i = 0; i < form->count; i++)
        win32_object_forget(form->parts[i]);

    curl_mime_free(form->mime);
    free(form->parts);
    free(form);
    win32_object_forget(number);
    return 0;
}

CDECL(curl, curl_mime_name, uint32_t part, uint32_t name) { return curl_mime_name(win32_object(part), pointer(name)); }

// -1 is CURL_ZERO_TERMINATED at the guest's size_t width
CDECL(curl, curl_mime_data, uint32_t part, uint32_t data, uint32_t size)
{
    return curl_mime_data(win32_object(part), pointer(data), size == UINT32_MAX ? CURL_ZERO_TERMINATED : size);
}

CDECL(curl, curl_mime_filedata, uint32_t part, uint32_t name)
{
    char host[PATH_MAX];

    if (!name || !win32_host_path(text(name), host, sizeof host))
        return CURLE_READ_ERROR;

    return curl_mime_filedata(win32_object(part), host);
}

// varargs: the value is read the way the option's type says; guest callbacks and lists can't be
// bridged
CDECL(curl, curl_easy_setopt, uint32_t handle, uint32_t option)
{
    const struct curl_easyoption *known = curl_easy_option_by_id((CURLoption)option);
    CURL *easy = win32_object(handle);
    uint32_t value = arg(c, 2);

    if (!known || !easy)
        return CURLE_UNKNOWN_OPTION;

    switch (known->type) {
    case CURLOT_LONG:
    case CURLOT_VALUES: return curl_easy_setopt(easy, known->id, (long)(int32_t)value);
    case CURLOT_OFF_T: return curl_easy_setopt(easy, known->id, (curl_off_t)((uint64_t)arg(c, 3) << 32 | value));
    case CURLOT_STRING: return known->id == CURLOPT_CAINFO ? CURLE_OK : curl_easy_setopt(easy, known->id, pointer(value));
    case CURLOT_OBJECT:
        if (known->id == CURLOPT_MIMEPOST) {
            Form *form = win32_object(value);
            return curl_easy_setopt(easy, CURLOPT_MIMEPOST, form ? form->mime : NULL);
        }
        break;
    default: break;
    }

    fprintf(stderr, "isaac: curl option %s is not bridged\n", known->name);
    return CURLE_UNKNOWN_OPTION;
}

// let other guest threads run while we wait on the network
CDECL(curl, curl_easy_perform, uint32_t handle)
{
    CURL *easy = win32_object(handle);

    rt_leave();
    CURLcode result = curl_easy_perform(easy);
    rt_enter();
    return result;
}

CDECL(curl, curl_easy_strerror, uint32_t code)
{
    static uint32_t texts[CURL_LAST];

    if (code >= CURL_LAST)
        code = CURL_LAST - 1;

    if (!texts[code])
        texts[code] = rt_strdup(curl_easy_strerror((CURLcode)code));

    return texts[code];
}
