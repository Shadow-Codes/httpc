#include "munit.h"
#include "parser.h"

static MunitResult test_correct_http_response(const MunitParameter params[], void *user_data) {
    (void)params;
    (void)user_data;

    char http_request[] = "GET / HTTP/1.1\r\nHost: localhost:8080\r\n\r\n";
    http_request_t result;
    int status = parse_request(http_request, &result);

    munit_assert_string_equal(result.method, "GET");
    munit_assert_string_equal(result.request_target, "/");
    munit_assert_string_equal(result.protocol, "HTTP/1.1");
    munit_assert_string_equal(result.host, "localhost:8080");
    munit_assert_int(status, ==, 0);

    return MUNIT_OK;
}

static MunitResult test_request_with_query_string(const MunitParameter params[], void *user_data) {
    (void)params;
    (void)user_data;

    char http_request[] = "GET /index.html?v=2 HTTP/1.1\r\nHost: localhost\r\n\r\n";
    http_request_t result;
    int status = parse_request(http_request, &result);

    munit_assert_int(status, ==, 0);
    munit_assert_string_equal(result.request_target, "/index.html");

    return MUNIT_OK;
}

static MunitResult test_host_without_space(const MunitParameter params[], void *user_data) {
    (void)params;
    (void)user_data;

    char http_request[] = "GET / HTTP/1.1\r\nHost:foo\r\n\r\n";
    http_request_t result;
    int status = parse_request(http_request, &result);

    munit_assert_string_equal(result.method, "GET");
    munit_assert_string_equal(result.request_target, "/");
    munit_assert_string_equal(result.protocol, "HTTP/1.1");
    munit_assert_string_equal(result.host, "foo");
    munit_assert_int(status, ==, 0);

    return MUNIT_OK;
}

static MunitResult test_wrong_http_response(const MunitParameter params[], void *user_data) {
    (void)params;
    (void)user_data;

    char bad_http_request[] = "Clearly not a real request";
    http_request_t result;
    int status = parse_request(bad_http_request, &result);

    munit_assert_int(status, ==, -1);

    return MUNIT_OK;
}

static MunitResult test_unsupported_method(const MunitParameter params[], void *user_data) {
    (void)params;
    (void)user_data;

    char unsupported_method_request[] = "POST / HTTP/1.1\r\nHost: localhost:8080\r\n\r\n";
    http_request_t result;
    int status = parse_request(unsupported_method_request, &result);

    munit_assert_int(status, ==, 405);

    return MUNIT_OK;
}

static MunitResult test_bad_protocol(const MunitParameter params[], void *user_data) {
    (void)params;
    (void)user_data;

    char bad_protocol_request[] = "GET / HTTP/9.9\r\nHost: localhost:8080\r\n\r\n";
    http_request_t result;
    int status = parse_request(bad_protocol_request, &result);

    munit_assert_int(status, ==, 505);

    return MUNIT_OK;
}

static MunitResult test_missing_protocol(const MunitParameter params[], void *user_data) {
    (void)params;
    (void)user_data;

    char missing_protocol_request[] = "GET /\r\nHost: localhost:8080\r\n\r\n";
    http_request_t result;
    int status = parse_request(missing_protocol_request, &result);

    munit_assert_int(status, ==, -1);

    return MUNIT_OK;
}

static MunitResult test_double_space_as_file_request(const MunitParameter params[],
                                                     void *user_data) {
    (void)params;
    (void)user_data;

    char double_space_request[] = "GET  HTTP/1.1\r\nHost: localhost\r\n\r\n";
    http_request_t result;
    int status = parse_request(double_space_request, &result);

    munit_assert_int(status, ==, 400);

    return MUNIT_OK;
}

static MunitResult test_header_length_exceeding_field_size(const MunitParameter params[],
                                                           void *user_data) {
    (void)params;
    (void)user_data;

    char request_with_extra_long_header[] =
        "GET / HTTP/1.1\r\nX-Very-Long-Custom-Header-Name-Exceeding-Sixty-Four-Characters-Now: "
        "value\r\n\r\n";
    http_request_t result;
    int status = parse_request(request_with_extra_long_header, &result);

    munit_assert_int(status, ==, 431);

    return MUNIT_OK;
}

// {name, test_func, setup, teardown, options, parameters}
static MunitTest tests[] = {
    {"/test_correct_response", test_correct_http_response, NULL, NULL, MUNIT_TEST_OPTION_NONE,
     NULL},
    {"/test_request_with_query_string", test_request_with_query_string, NULL, NULL,
     MUNIT_TEST_OPTION_NONE, NULL},
    {"/test_host_without_space", test_host_without_space, NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
    {"/test_wrong_response", test_wrong_http_response, NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
    {"/test_unsupported_method", test_unsupported_method, NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
    {"/test_bad_protocol", test_bad_protocol, NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
    {"/test_missing_protocol", test_missing_protocol, NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
    {"/test_double_space_as_file_request", test_double_space_as_file_request, NULL, NULL,
     MUNIT_TEST_OPTION_NONE, NULL},
    {"/test_header_length_with_exceeding_field_size", test_header_length_exceeding_field_size, NULL,
     NULL, MUNIT_TEST_OPTION_NONE, NULL},
    {NULL, NULL, NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
};

// {name, arr_of_tests, suites(sub suites), iterations, options }
static const MunitSuite suite = {
    "/parser_tests", tests, NULL, 1, MUNIT_SUITE_OPTION_NONE,
};

int main(int argc, char *argv[]) { return munit_suite_main(&suite, NULL, argc, argv); }
