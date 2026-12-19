// Guest UI and media are not present in the host-only LDN harnesses.
const char *g_save_dir = ".";
void vsock_peer_gone(uint32_t ip) { (void)ip; }
void partsync_aux_received(const void *data, uint32_t len) { (void)data; (void)len; }
bool presence_hunter_name(char *out, size_t size) { if (size) *out = 0; return false; }
void overlay_notice_for(const char *title, const char *text, uint32_t ms) { (void)ms; overlay_notice(title, text); }
uint32_t modlist_build(uint8_t *out, uint32_t max) {
    if (max < MODLIST_HEADER) return 0;
    memset(out, 0, MODLIST_HEADER);
    out[0] = MODLIST_FORMAT;
    return MODLIST_HEADER;
}
double rt_uptime(void) { return 0; }
uint32_t kernel_current_thread_handle(void) { return 0; }
int kernel_game_callers(uint32_t sp, char *line, size_t size) { (void)sp; if (size) line[0] = 0; return 0; }
