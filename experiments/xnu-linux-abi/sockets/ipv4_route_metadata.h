/* Linux-only route attributes, owned by the corresponding native route. */
struct rd_ipv4_route_metadata {
    uint32_t preferred;
    uint32_t priority;
    uint8_t protocol;
    uint8_t scope;
};
