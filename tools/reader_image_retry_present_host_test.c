/* SPDX-License-Identifier: Apache-2.0
 * Use the host panel recorder at the end of the image recovery path. */
#define main present_routing_cases
#include "reader_present_host_test.c"
#undef main

void verify_recovered_image_output(bool page_redraw, bool image_page, bool gray_refresh) {
    reader_present_request_t request = reset();
    request.turn_pending = false;
    request.refresh = page_redraw ? READER_PRESENT_PAGE : READER_PRESENT_AREA;
    request.image_page = image_page;
    request.image_gray_refresh = gray_refresh;
    assert(page_redraw && image_page && gray_refresh);
    assert(reader_present_output(&hl, &request).error == EPD_DRAW_SUCCESS);
    assert(outputs == 1 && count == 1);
    expect(0, WHOLE, &E0470_FULL_WAVEFORM, MODE_GC16, none);
    puts("PASS: recovered image-only page presented once with GC16");
}
