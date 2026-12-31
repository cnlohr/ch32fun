/* Continue on the synthetic central's authenticated, subscribed connection.
 * No real switches, host keyboard events or persistent storage. */
static void samples(int pressed)
{
    for (unsigned i=0;i<3;++i) button_sample(pressed);
}

static void expect_input(unsigned handle,int pressed)
{
    byte got[11],want[11]={0x1b,LE(handle),0,0,pressed ? 4 : 0};
    read_sdu(4,got,sizeof got);
    assert(same(got,want,sizeof got));
}

static void quiet_input(void)
{
    assert(!closed && link_state.host.rd==link_state.host.wr);
}

static void config_write(unsigned handle,int enabled)
{
    byte response;
    att_receive((byte[]){18,LE(handle),enabled,0},5);
    read_sdu(4,&response,1);
    assert(response==19);
}

static void exercise_hid(void)
{
    byte buf[23];
    assert(ready() && profile.mode && id.notify && !id.boot_notify);
    unsigned saved=writes;
    config_write(IN_CFG,1);
    assert(writes==saved);
    samples(1);
    expect_input(INPUT,1);
    att_receive((byte[]){0x52,LE(CONTROL),0},4);
    assert(!ready());
    samples(0); // the user lets go while suspended
    quiet_input();
    att_receive((byte[]){0x52,LE(CONTROL),1},4);
    assert(ready());
    samples(0);
    expect_input(INPUT,0);
    samples(0);
    quiet_input();

    // A quick suspend/resume can fit between two GPIO samples.
    samples(1);
    expect_input(INPUT,1);
    att_receive((byte[]){0x52,LE(CONTROL),0},4);
    att_receive((byte[]){0x52,LE(CONTROL),1},4);
    samples(1);
    expect_input(INPUT,0);
    samples(1);
    samples(0);
    quiet_input();

    // Boot and report subscriptions are independent. Changing an inactive
    // subscription does not disturb a press on the active characteristic.
    samples(1);
    expect_input(INPUT,1);
    config_write(BOOT_CFG,1);
    assert(writes==saved+1);
    samples(1);
    quiet_input();
    att_receive((byte[]){0x52,LE(MODE),0},4);
    assert(ready() && !profile.mode);
    samples(1);
    expect_input(BOOT_INPUT,0);
    samples(1);
    samples(0);
    quiet_input();
    samples(1);
    expect_input(BOOT_INPUT,1);
    config_write(BOOT_CFG,0);
    assert(!ready());
    samples(0);
    att_receive((byte[]){10,LE(BOOT_INPUT)},3);
    read_sdu(4,buf,9);
    assert(same(buf,(byte[9]){11},9));
    config_write(BOOT_CFG,1);
    samples(0);
    expect_input(BOOT_INPUT,0);
    samples(0);
    quiet_input();

    att_receive((byte[]){0x52,LE(BOOT_OUTPUT),0xe2},4);
    att_receive((byte[]){10,LE(OUTPUT)},3);
    read_sdu(4,buf,2);
    assert(buf[0]==11 && buf[1]==2);
    att_receive((byte[]){18,LE(OUTPUT),0},4);
    read_sdu(4,buf,1);
    assert(buf[0]==19 && !profile.leds);
    att_receive((byte[]){0x52,LE(MODE),1},4);
    samples(0);
    quiet_input();

    // Drop an unsent key on suspend but keep both ATT reads in order.
    att_receive((byte[]){10,LE(MODE)},3);
    samples(1);
    att_receive((byte[]){10,LE(OUTPUT)},3);
    att_receive((byte[]){0x52,LE(CONTROL),0},4);
    read_sdu(4,buf,2);
    assert(buf[0]==11 && buf[1]==1);
    read_sdu(4,buf,2);
    assert(buf[0]==11 && !buf[1]);
    quiet_input();
    att_receive((byte[]){0x52,LE(CONTROL),1},4);
    samples(0);
    expect_input(INPUT,0);
    samples(0);
    quiet_input();
    // A full host queue must not close the connection. Leave one free
    // entry for ATT and retry the stable state once the queue drains.
    for (unsigned i=0;i<11;++i) att_receive((byte[]){10,LE(MODE)},3);
    samples(1);
    assert(!closed && !profile.button.sent);
    for (unsigned i=0;i<11;++i) {
        read_sdu(4,buf,2);
        assert(buf[0]==11 && buf[1]==1);
    }
    button_sample(1);
    expect_input(INPUT,1);
    samples(0);
    expect_input(INPUT,0);
    quiet_input();

    // Hold an encrypted press for retry. A suspension can clear a queued
    // release, but the prepared bytes and their packet counter stay fixed.
    memset(frame,0,sizeof frame);
    uint64_t counter=link_state.tx;
    samples(1);
    prepare_frame(0);
    assert(frame[0].report && frame[0].valid && frame[0].data[1]==19);
    Frame repeat=frame[0];
    samples(0);
    unsigned cancelled=link_state.cancelled;
    att_receive((byte[]){0x52,LE(CONTROL),0},4);
    assert(link_state.cancelled==cancelled+1);
    prepare_frame(0);
    assert(link_state.tx==counter+1 && same(frame[0].data,repeat.data,21));
    assert(ccm(link_state.key,link_state.iv,counter,0,2,repeat.data+2,15,1));
    assert(same(repeat.data+2,(byte[15]){11,0,4,0,0x1b,INPUT,0,0,0,4},15));
    quiet_input();
    att_receive((byte[]){0x52,LE(CONTROL),1},4);
    samples(0);
    expect_input(INPUT,0);
    quiet_input();
    puts("PASS HID suspend, held switch, mode change, CCCDs, output LEDs and queued input");
}
