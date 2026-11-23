"""Apply the opt-in network lifecycle patch to the pinned project-local SDK.

Security 2, BLE transport and credential NVS writes stay upstream.
Disconnect moves from BLE startup to an explicit Wi-Fi credential submission.
Other projects keep upstream behavior when the Kconfig symbol is absent.
"""
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
sdk = root / '.tools/esp-idf'
expected = 'b774170ff46c393eeb5e495ea37936038d3f4f4f'
head = subprocess.check_output(['git', '-C', str(sdk), 'rev-parse', 'HEAD'], text=True).strip()
if head != expected:
    raise SystemExit('SDK commit differs from pinned v5.5.5; review the lifecycle patch first.')
path = sdk / 'components/wifi_provisioning/src/manager.c'
source = path.read_text(encoding='utf-8')
original = source
marker = '#if !CONFIG_MSP_PRESERVE_WIFI_ON_BLE'
if marker not in source:
    function = source.index('esp_err_t wifi_prov_mgr_start_provisioning(')
    start = source.index('    ret = esp_wifi_set_storage(WIFI_STORAGE_RAM);', function)
    end = source.index('\n#ifdef CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_0', start)
    block = source[start:end]
    if block.count('esp_wifi_disconnect()') != 1 or block.count('esp_wifi_set_config(') != 1:
        raise SystemExit('Unexpected upstream provisioning-start block; refusing to patch.')
    source = source[:start] + marker + '\n' + block + '\n#endif // CONFIG_MSP_PRESERVE_WIFI_ON_BLE\n' + source[end:]

submit_marker = '/* MSP: disconnect only for an explicit authenticated Wi-Fi update. */'
if submit_marker not in source:
    function = source.index('esp_err_t wifi_prov_mgr_configure_sta(')
    start = source.index('    if (esp_wifi_set_config(WIFI_IF_STA, wifi_cfg)', function)
    source = source[:start] + '''#if CONFIG_MSP_PRESERVE_WIFI_ON_BLE
    /* MSP: disconnect only for an explicit authenticated Wi-Fi update. */
    esp_err_t disconnect_result = esp_wifi_disconnect();
    if (disconnect_result != ESP_OK && disconnect_result != ESP_ERR_WIFI_NOT_CONNECT) {
        RELEASE_LOCK(prov_ctx_lock);
        return disconnect_result;
    }
#endif
''' + source[start:]

scan_marker = '/* MSP: scanning also works after successful provisioning. */'
if scan_marker not in source:
    original_scan = '    /* If scan completed then update scan result */\n    if (prov_ctx->prov_state == WIFI_PROV_STATE_STARTED &&'
    if source.count(original_scan) != 1:
        raise SystemExit('Unexpected SDK scan event handler; refusing to patch.')
    source = source.replace(original_scan, '''    /* MSP: scanning also works after successful provisioning. */
#if CONFIG_MSP_PRESERVE_WIFI_ON_BLE
    if (prov_ctx->scanning &&
#else
    if (prov_ctx->prov_state == WIFI_PROV_STATE_STARTED &&
#endif''', 1)

owner_marker = '/* MSP: the application owns reconnection after a successful configuration. */'
if owner_marker not in source:
    start = source.index('    /* Only handle events when credential is received and')
    source = source[:start] + '''#if CONFIG_MSP_PRESERVE_WIFI_ON_BLE
    /* MSP: the application owns reconnection after a successful configuration. */
    if (prov_ctx->prov_state == WIFI_PROV_STATE_SUCCESS &&
        event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        RELEASE_LOCK(prov_ctx_lock);
        return;
    }
#endif

''' + source[start:]

update_marker = '/* MSP: explicit credential updates can follow success without a destructive reset. */'
if update_marker not in source:
    function = source.index('esp_err_t wifi_prov_mgr_configure_sta(')
    start = source.index('    if (prov_ctx->prov_state >= WIFI_PROV_STATE_CRED_RECV)', function)
    source = source[:start] + '''#if CONFIG_MSP_PRESERVE_WIFI_ON_BLE
    /* MSP: explicit credential updates can follow success without a destructive reset. */
    if (prov_ctx->prov_state == WIFI_PROV_STATE_SUCCESS || prov_ctx->prov_state == WIFI_PROV_STATE_FAIL) {
        prov_ctx->prov_state = WIFI_PROV_STATE_STARTED;
        prov_ctx->connection_attempts_completed = 0;
    }
#endif
''' + source[start:]
source = source.replace(update_marker + '\n    if (prov_ctx->prov_state == WIFI_PROV_STATE_SUCCESS) {',
                        update_marker + '\n    if (prov_ctx->prov_state == WIFI_PROV_STATE_SUCCESS || prov_ctx->prov_state == WIFI_PROV_STATE_FAIL) {')
if source != original:
    path.write_text(source, encoding='utf-8', newline='\n')
    print('Applied ESP-IDF opt-in network lifecycle patch.')
else:
    print('ESP-IDF network lifecycle patch already applied.')

# Check authorization after decryption and before invoking ANY business handler.
# The mandatory application hook has no weak fallback: missing policy fails link.
path = sdk / 'components/protocomm/src/common/protocomm.c'
source = path.read_text(encoding='utf-8')
marker = '/* MSP: authorize every encrypted business endpoint. */'
if marker not in source:
    # Match the pinned upstream indentation, not unrelated handler code.
    anchor = '            /* Invoke the request handler */'
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected protocomm dispatch; refusing ownership patch.')
    source = source.replace(anchor, '''#if CONFIG_MSP_SINGLE_OWNER
            /* MSP: authorize every encrypted business endpoint. */
            extern bool msp_owner_endpoint_allowed(const char *name);
            if (!msp_owner_endpoint_allowed(ep_name)) {
                free(dec_inbuf);
                return ESP_ERR_INVALID_STATE;
            }
#endif
''' + anchor, 1)
# Secret request plaintext must not remain in freed heap blocks. A decrypt
# failure can return NULL and a negative output length, so centralize cleanup
# behind a pointer/length guard and make the patch safe to reapply.
if '#include "mbedtls/platform_util.h"' not in source:
    source = source.replace('#include <protocomm.h>', '#include <protocomm.h>\n#include "mbedtls/platform_util.h"', 1)
helper_marker = '/* MSP: release decrypted request buffers only with a valid bounded length. */'
if helper_marker not in source:
    anchor = '#include "protocomm_priv.h"'
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected protocomm include block; refusing safe-cleanup patch.')
    source = source.replace(anchor, anchor + '''

/* MSP: release decrypted request buffers only with a valid bounded length. */
static void msp_free_decrypted_request(void *buffer, ssize_t length)
{
    if (buffer != NULL && length > 0) {
        mbedtls_platform_zeroize(buffer, (size_t)length);
    }
    free(buffer);
}
''', 1)
lines = source.splitlines()
cleaned = []
index = 0
while index < len(lines):
    line = lines[index]
    stripped = line.strip()
    if stripped == 'mbedtls_platform_zeroize(dec_inbuf, dec_inbuf_len);' and index + 1 < len(lines) and lines[index + 1].strip() == 'free(dec_inbuf);':
        indent = line[:len(line) - len(line.lstrip())]
        cleaned.append(indent + 'msp_free_decrypted_request(dec_inbuf, dec_inbuf_len);')
        index += 2
        continue
    if stripped == 'free(dec_inbuf);':
        indent = line[:len(line) - len(line.lstrip())]
        cleaned.append(indent + 'msp_free_decrypted_request(dec_inbuf, dec_inbuf_len);')
    else:
        cleaned.append(line)
    index += 1
repaired = '\n'.join(cleaned) + '\n'
if repaired != path.read_text(encoding='utf-8'):
    path.write_text(repaired, encoding='utf-8', newline='\n')
    print('Applied bounded ESP-IDF decrypted-request cleanup patch.')

# Upstream dynamically generated salts lose leading zero bytes through MPI
# serialization. Keep the requested width to avoid overreading a short buffer.
path = sdk / 'components/protocomm/src/crypto/srp6a/esp_srp.c'
source = path.read_text(encoding='utf-8')
marker = '/* MSP: preserve fixed-width dynamically generated salt. */'
if marker not in source:
    anchor = '    hd->bytes_s = esp_mpi_to_bin(hd->s, &str_salt_len);'
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected SRP salt generation; refusing width patch.')
    source = source.replace(anchor, '''#if CONFIG_MSP_SINGLE_OWNER
    /* MSP: preserve fixed-width dynamically generated salt. */
    str_salt_len = salt_len;
    hd->bytes_s = calloc(1, salt_len);
    if (hd->bytes_s && mbedtls_mpi_write_binary(hd->s, (unsigned char *)hd->bytes_s, salt_len) != 0) {
        free(hd->bytes_s);
        hd->bytes_s = NULL;
    }
#else
''' + anchor + '\n#endif', 1)
    path.write_text(source, encoding='utf-8', newline='\n')
    print('Applied fixed-width SRP salt serialization patch.')

# The pinned browser SRP client treats salt as an integer, so generation must
# avoid a leading zero byte as well as retaining the declared 16-byte width.
source = path.read_text(encoding='utf-8')
marker = '/* MSP: regenerate a leading-zero salt for integer-based clients. */'
if marker not in source:
    anchor = '    esp_mpi_get_rand(hd->s, 8 * salt_len, -1, 0);'
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected random salt call; refusing compatibility patch.')
    source = source.replace(anchor, '''#if CONFIG_MSP_SINGLE_OWNER
    /* MSP: regenerate a leading-zero salt for integer-based clients. */
    do {
        if (esp_mpi_get_rand(hd->s, 8 * salt_len, -1, 0) != 0) goto error;
    } while (esp_mpi_sizeof(hd->s) != salt_len);
#else
''' + anchor + '\n#endif', 1)
    path.write_text(source, encoding='utf-8', newline='\n')
    print('Applied SRP fixed-width client compatibility patch.')

# Report a rejected proof using the existing Security 2 status field. This lets
# revoked clients stop retrying instead of repeatedly occupying a GATT link.
path = sdk / 'components/protocomm/src/security/security2.c'
source = path.read_text(encoding='utf-8')
decrypt_input_marker = '/* MSP: reject malformed ciphertext before subtracting the GCM tag length. */'
if decrypt_input_marker not in source:
    anchor = '''                              uint8_t **outbuf, ssize_t *outlen)
{
    session_t *cur_session = (session_t *) handle;'''
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected Security 2 decrypt entry; refusing input-length guard.')
    source = source.replace(anchor, '''                              uint8_t **outbuf, ssize_t *outlen)
{
    /* MSP: reject malformed ciphertext before subtracting the GCM tag length. */
    if (!inbuf || inlen < AES_GCM_TAG_LEN || !outbuf || !outlen) {
        return ESP_ERR_INVALID_ARG;
    }
    *outbuf = NULL;
    *outlen = 0;
    session_t *cur_session = (session_t *) handle;''', 1)
    path.write_text(source, encoding='utf-8', newline='\n')
    print('Applied Security 2 decrypt input-length guard.')
if 'STATUS__InvalidSecParam' in source:
    source = source.replace('STATUS__InvalidSecParam', 'STATUS__CryptoError')
    path.write_text(source, encoding='utf-8', newline='\n')
marker = '/* MSP: return explicit authentication rejection without authorizing a session. */'
if marker not in source:
    start = source.index('    if (esp_srp_exchange_proofs(')
    end = source.index('    hexdump("Device proof"', start)
    block = source[start:end]
    anchor = '        return ESP_FAIL;'
    if block.count(anchor) != 1:
        raise SystemExit('Unexpected SRP rejection handling; refusing status patch.')
    block = block.replace(anchor, '''#if CONFIG_MSP_SINGLE_OWNER
        /* MSP: return explicit authentication rejection without authorizing a session. */
        Sec2Payload *out = calloc(1, sizeof(Sec2Payload));
        S2SessionResp1 *rejected = calloc(1, sizeof(S2SessionResp1));
        if (!out || !rejected) {
            free(out);
            free(rejected);
            return ESP_ERR_NO_MEM;
        }
        sec2_payload__init(out);
        s2_session_resp1__init(rejected);
        rejected->status = STATUS__CryptoError;
        out->msg = SEC2_MSG_TYPE__S2Session_Response1;
        out->payload_case = SEC2_PAYLOAD__PAYLOAD_SR1;
        out->sr1 = rejected;
        resp->sec_ver = SEC_SCHEME_VERSION__SecScheme2;
        resp->proto_case = SESSION_DATA__PROTO_SEC2;
        resp->sec2 = out;
        return ESP_OK;
#else
''' + anchor + '\n#endif', 1)
    source = source[:start] + block + source[end:]
    path.write_text(source, encoding='utf-8', newline='\n')
    print('Applied explicit Security 2 rejection status patch.')

# Codex access tokens are bearer values up to 4 KiB. ESP-IDF's default
# 512-byte HTTP TX scratch and malloc-backed header value put the token on
# internal RAM and cannot serialize the request. Keep only oversized headers
# and this opt-in TX scratch in PSRAM; all ordinary ESP HTTP clients retain
# their upstream allocation path.
http_header_path = sdk / 'components/esp_http_client/lib/http_header.c'
source = http_header_path.read_text(encoding='utf-8')
if 'MSP: large request headers live in PSRAM.' not in source:
    source = source.replace('#include "http_utils.h"', '#include "http_utils.h"\n#include "esp_heap_caps.h"', 1)
    source = source.replace('    char *value;                        /*!< value */',
        '    char *value;                        /*!< value */\n    bool value_in_spiram;', 1)
    anchor = 'STAILQ_HEAD(http_header, http_header_item);'
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected ESP HTTP header type; refusing PSRAM header patch.')
    source = source.replace(anchor, anchor + '''

/* MSP: large request headers live in PSRAM. */
static char *header_value_copy(const char *value, bool *value_in_spiram)
{
    const size_t length = strlen(value);
    *value_in_spiram = length > 1024;
    if (!*value_in_spiram) return strdup(value);
    char *copy = heap_caps_malloc(length + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (copy) memcpy(copy, value, length + 1);
    return copy;
}

static void header_value_free(http_header_item_handle_t item)
{
    if (item->value) {
        const size_t length = strlen(item->value);
        volatile unsigned char *value = (volatile unsigned char *)item->value;
        for (size_t i = 0; i < length; ++i) value[i] = 0;
    }
    if (item->value_in_spiram) heap_caps_free(item->value);
    else free(item->value);
    item->value = NULL;
    item->value_in_spiram = false;
}
''', 1)
    source = source.replace('    HTTP_GOTO_ON_FALSE_DBG(http_utils_assign_string(&item->value, value, -1), ESP_ERR_NO_MEM, _header_new_item_exit, TAG, "Failed to assign string");',
        '    item->value = header_value_copy(value, &item->value_in_spiram);\n    HTTP_GOTO_ON_FALSE_DBG(item->value, ESP_ERR_NO_MEM, _header_new_item_exit, TAG, "Failed to assign string");', 1)
    source = source.replace('''        free(item->value);
        item->value = strdup(value);
        http_utils_trim_whitespace(&item->value);''', '''        bool next_in_spiram = false;
        char *next_value = header_value_copy(value, &next_in_spiram);
        if (!next_value) return ESP_ERR_NO_MEM;
        header_value_free(item);
        item->value = next_value;
        item->value_in_spiram = next_in_spiram;
        http_utils_trim_whitespace(&item->value);''', 1)
    source = source.replace('    free(item->value);', '    header_value_free(item);')
    http_header_path.write_text(source, encoding='utf-8', newline='\n')

http_client_header = sdk / 'components/esp_http_client/include/esp_http_client.h'
source = http_client_header.read_text(encoding='utf-8')
if 'buffer_size_tx_spiram' not in source:
    anchor = '    int                         buffer_size_tx;           /*!< HTTP transmit buffer size */'
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected ESP HTTP client config; refusing PSRAM TX buffer patch.')
    source = source.replace(anchor, anchor + '\n    bool                        buffer_size_tx_spiram;     /*!< Place large request/header scratch in PSRAM */', 1)
    http_client_header.write_text(source, encoding='utf-8', newline='\n')

http_client_path = sdk / 'components/esp_http_client/esp_http_client.c'
source = http_client_path.read_text(encoding='utf-8')
if 'buffer_size_tx_spiram' not in source:
    source = source.replace('#include "esp_http_client.h"', '#include "esp_http_client.h"\n#include "esp_heap_caps.h"', 1)
    anchor = '    int                         buffer_size_tx;'
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected ESP HTTP client state; refusing PSRAM TX buffer patch.')
    source = source.replace(anchor, anchor + '\n    bool                        buffer_size_tx_spiram;', 1)
    anchor = '    client->buffer_size_tx = config->buffer_size_tx;'
    source = source.replace(anchor, anchor + '\n    client->buffer_size_tx_spiram = config->buffer_size_tx_spiram;', 1)
    anchor = '(client->request->buffer->data  = malloc(client->buffer_size_tx))'
    if source.count(anchor) != 1:
        raise SystemExit('Unexpected ESP HTTP TX allocation; refusing PSRAM TX buffer patch.')
    source = source.replace(anchor, '''(client->request->buffer->data  = client->buffer_size_tx_spiram
                        ? heap_caps_malloc(client->buffer_size_tx, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
                        : malloc(client->buffer_size_tx))''', 1)
    source = source.replace('''            free(client->request->buffer->data);''', '''            if (client->buffer_size_tx_spiram) heap_caps_free(client->request->buffer->data);
            else free(client->request->buffer->data);''', 1)
    http_client_path.write_text(source, encoding='utf-8', newline='\n')

# A persisted AI credential can outlive a disconnected browser/proxy request.
# ESP-IDF's response sender assumes its request and socket metadata remain
# present; guard that boundary so a stale/closed session returns a send error
# instead of dereferencing a null socket record and rebooting the device.
http_server_txrx = sdk / 'components/esp_http_server/src/httpd_txrx.c'
source = http_server_txrx.read_text(encoding='utf-8')
if 'MSP: reject a response whose socket record is gone.' not in source:
    function = source.index('static esp_err_t httpd_send_all(')
    anchor = '    struct httpd_req_aux *ra = r->aux;'
    start = source.index(anchor, function)
    source = source[:start] + '''    if (r == NULL || buf == NULL || r->aux == NULL) {
        ESP_LOGE(TAG, "MSP: invalid request while sending HTTP response");
        return ESP_ERR_HTTPD_RESP_SEND;
    }
    struct httpd_req_aux *ra = r->aux;
    /* MSP: reject a response whose socket record is gone. */
    if (ra->sd == NULL || ra->sd->send_fn == NULL || ra->sd->fd < 0) {
        ESP_LOGE(TAG, "MSP: HTTP response session metadata unavailable");
        return ESP_ERR_HTTPD_RESP_SEND;
    }''' + source[start + len(anchor):]
    http_server_txrx.write_text(source, encoding='utf-8', newline='\n')
