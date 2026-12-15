// Exercise authenticated Plex timeline requests using a mock console HTTP stack.
// GPL-3.0-or-later.
#include "net.h"
#include "plex_timeline.h"
#include "plex_video.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static const struct pv_config config = {
    .base = "https://plex.test:32400",
    .headers = "X-Plex-Token: TEST_FIXTURE_ONLY\r\nX-Plex-Client-Identifier: plexvideo-fixture\r\n"
};

static struct {
    const char *query;
    int status[2], method[2], count, sent, closed;
    int quick, have_token, have_client, redirected_disabled, disable_error;
    uint32_t connect_timeout, send_timeout, recv_timeout;
} mock;

int sceNetInit(void) { return 0; }
int sceNetPoolCreate(const char *name, int size, int flags) {
    assert(name && size > 0 && !flags);
    return 1;
}
int sceSslInit(size_t size) { assert(size > 0); return 2; }
int sceHttpInit(int pool, int ssl, size_t size) {
    assert(pool == 1 && ssl == 2 && size > 0);
    return 3;
}
int sceHttpCreateTemplate(int context, const char *agent, int version, int proxy) {
    assert(context == 3 && agent && version == 2 && proxy == 1);
    return 4;
}
int sceHttpSetAutoRedirect(int request, int value) {
    assert(request == 6 && !value && !mock.have_token);
    if (mock.disable_error) return -1;
    mock.redirected_disabled = 1;
    return 0;
}

int sceHttpCreateConnectionWithURL(int template, const char *url, bool keep_alive) {
    assert(template == 4 && keep_alive && mock.sent < mock.count);
    size_t base_length = strlen(config.base);
    assert(!strncmp(url, config.base, base_length) && !strcmp(url + base_length, mock.query));
    assert(!strstr(url, "TEST_FIXTURE_ONLY"));
    return 5;
}
int sceHttpCreateRequestWithURL(int connection, int method, const char *url, uint64_t size) {
    assert(connection == 5 && method == mock.method[mock.sent] && url && !size);
    mock.have_token = mock.have_client = mock.redirected_disabled = 0;
    mock.connect_timeout = mock.send_timeout = mock.recv_timeout = 0;
    return 6;
}
int sceHttpAddRequestHeader(int request, const char *name, const char *value, uint32_t mode) {
    assert(request == 6 && !mode && mock.redirected_disabled);
    if (!strcmp(name, "X-Plex-Token")) {
        assert(!strcmp(value, "TEST_FIXTURE_ONLY"));
        mock.have_token = 1;
    } else if (!strcmp(name, "X-Plex-Client-Identifier")) {
        assert(!strcmp(value, "plexvideo-fixture"));
        mock.have_client = 1;
    }
    return 0;
}
int sceHttpSetConnectTimeOut(int req, uint32_t timeout) {
    assert(req == 6);
    mock.connect_timeout = timeout;
    return 0;
}
int sceHttpSetSendTimeOut(int req, uint32_t timeout) {
    assert(req == 6);
    mock.send_timeout = timeout;
    return 0;
}
int sceHttpSetRecvTimeOut(int req, uint32_t timeout) {
    assert(req == 6);
    mock.recv_timeout = timeout;
    return 0;
}
int sceHttpSendRequest(int request, const void *body, size_t size) {
    assert(request == 6 && !body && !size);
    assert(mock.have_token && mock.have_client);
    assert(mock.connect_timeout == (mock.quick ? 2000000u : 10000000u));
    assert(mock.send_timeout == (mock.quick ? 2000000u : 0u));
    assert(mock.recv_timeout == (mock.quick ? 3000000u : 30000000u));
    return mock.status[mock.sent++] < 0 ? -1 : 0;
}
int sceHttpGetStatusCode(int req, int *status) {
    assert(req == 6 && mock.sent > 0);
    *status = mock.status[mock.sent - 1];
    return 0;
}
int sceHttpsGetSslError(int req, int *error, uint32_t *detail) {
    assert(req == 6);
    *error = 0;
    *detail = 0;
    return 0;
}
int sceHttpGetResponseContentLength(int req, int *result, uint64_t *length) {
    assert(req == 6 && !mock.quick);
    *result = 0;
    *length = 123;
    return 0;
}
int sceHttpReadData(int req, void *buffer, size_t length) {
    assert(req == 6 && !mock.quick && buffer && length);
    return 0;
}
int sceHttpDeleteRequest(int request) {
    assert(request == 6 && mock.closed < mock.sent + mock.disable_error);
    return 0;
}
int sceHttpDeleteConnection(int connection) {
    assert(connection == 5 && mock.closed < mock.sent + mock.disable_error);
    ++mock.closed;
    return 0;
}

static void expect(const char *query, int first_status, int fallback_status) {
    memset(&mock, 0, sizeof mock);
    mock.query = query;
    mock.quick = 1;
    mock.method[0] = 1;
    mock.method[1] = 0;
    mock.status[0] = first_status;
    mock.status[1] = fallback_status;
    mock.count = first_status == 405 ? 2 : 1;
}

static void check_requests(void) {
    assert(mock.sent == mock.count && mock.closed == mock.count);
}

int main(void) {
    const char *playing = "/:/timeline?ratingKey=139&key=%2Flibrary%2Fmetadata%2F139"
                          "&identifier=com.plexapp.plugins.library&state=playing&time=256432&duration=2759101";
    const char *paused = "/:/timeline?ratingKey=139&key=%2Flibrary%2Fmetadata%2F139"
                         "&identifier=com.plexapp.plugins.library&state=paused&time=256432&duration=2759101";
    const char *stopped = "/:/timeline?ratingKey=139&key=%2Flibrary%2Fmetadata%2F139"
                          "&identifier=com.plexapp.plugins.library&state=stopped&time=2759101&duration=2759101";

    expect(playing, 200, 0);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, 256432, 2759101) == PV_OK);
    check_requests();

    expect(paused, 405, 204);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PAUSED, 256432, 2759101) == PV_OK);
    check_requests();

    expect(stopped, 204, 0);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_STOPPED, 2759501, 2759101) == PV_OK);
    check_requests();

    expect("/:/timeline?ratingKey=139&key=%2Flibrary%2Fmetadata%2F139"
           "&identifier=com.plexapp.plugins.library&state=playing&time=0", 200, 0);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, 0, 0) == PV_OK);
    check_requests();

    expect(playing, 401, 0);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, 256432, 2759101) == PV_AUTH);
    check_requests();

    expect(playing, 405, 403);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, 256432, 2759101) == PV_AUTH);
    check_requests();

    expect(playing, 500, 0);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, 256432, 2759101) == PV_OFFLINE);
    check_requests();

    expect(playing, -1, 0);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, 256432, 2759101) == PV_OFFLINE);
    check_requests();

    expect(playing, 404, 0);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, 256432, 2759101) == PV_RESPONSE);
    check_requests();

    memset(&mock, 0, sizeof mock);
    const struct pv_config bad_config = {.base = "https://plex.test?else=1", .headers = "mock"};
    assert(pv_plex_timeline(&bad_config, "139", PV_TIMELINE_PLAYING, 1, 1000) == PV_CONFIG);
    assert(pv_plex_timeline(&config, "1&state=stopped", PV_TIMELINE_PLAYING, 1, 1000) == PV_RESPONSE);
    assert(pv_plex_timeline(&config, "", PV_TIMELINE_PLAYING, 1, 1000) == PV_RESPONSE);
    assert(pv_plex_timeline(&config, "139", (enum pv_timeline_state)99, 1, 1000) == PV_RESPONSE);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, -1, 1000) == PV_RESPONSE);
    assert(pv_plex_timeline(&config, "139", PV_TIMELINE_PLAYING, 1, -1) == PV_RESPONSE);
    check_requests();

    // Streaming GETs keep their original timeout and body handling.
    mock.query = "/test-stream";
    mock.status[0] = 200;
    mock.count = 1;
    net_stream *stream = NULL;
    assert(!net_open("https://plex.test:32400/test-stream", config.headers, &stream));
    assert(stream && net_length(stream) == 123 && !mock.closed);
    net_close(stream);
    check_requests();

    memset(&mock, 0, sizeof mock);
    mock.query = "/test-stream";
    mock.status[0] = 302;
    mock.count = 1;
    assert(net_open("https://plex.test:32400/test-stream", config.headers, &stream) == 302);
    assert(!stream);
    check_requests();
    mock.sent = mock.closed = 0;
    mock.disable_error = 1;
    assert(net_open("https://plex.test:32400/test-stream", config.headers, &stream) == NET_ESETUP);
    assert(!stream && !mock.have_token && !mock.sent && mock.closed == 1);

    puts("Plex timeline passed POST and legacy GET, timing, headers, and error handling");
    return 0;
}
