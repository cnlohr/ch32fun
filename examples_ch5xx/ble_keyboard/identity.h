/* Persistent bytes shared by the host test and the board. */
typedef struct {
    byte seed[32],address[6],irk[16],ltk[16],peer_irk[16],peer_id[7];
    byte bonded,notify,boot_notify;
} Identity;
static Identity id;
