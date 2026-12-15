
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
typedef int VAStatus;
enum {VA_STATUS_SUCCESS=0,VA_STATUS_ERROR_INVALID_PARAMETER=1,VA_STATUS_ERROR_OPERATION_FAILED=2,VA_STATUS_ERROR_ALLOCATION_FAILED=3};
typedef struct {unsigned num_planes,pitches[3],offsets[3],data_size;} VAImage;
struct v4l2r_frame_view {unsigned pitch,height,nb_planes;void *map[1];size_t plane_size[1];};
struct v4l2r_buffer {void *data;size_t size;};
static size_t v4l2r_buffer_bytes(const struct v4l2r_buffer *b){return b->size;}
static VAStatus image_copy_p210_y210(const struct v4l2r_frame_view *view,
				   const VAImage *image, struct v4l2r_buffer *buffer,
				   unsigned int width, unsigned int height, bool upload)
{
	size_t pitch = view->pitch;
	size_t pairs = ((size_t)width + 1) / 2;
	size_t row = pairs * 4;
	uint64_t coff = (uint64_t)pitch * view->height;
	uint64_t y_end, uv_end, img_end;
	uint8_t *scratch, *yr, *uvr;

	if (!width || !height || (width & 1) || view->nb_planes != 1 ||
	    !view->map[0] || !buffer->data || image->num_planes != 1 ||
	    row > pitch || 2 * row > image->pitches[0])
		return VA_STATUS_ERROR_INVALID_PARAMETER;
	y_end = (uint64_t)(height - 1) * pitch + row;
	uv_end = coff + y_end;
	img_end = image->offsets[0] +
		(uint64_t)(height - 1) * image->pitches[0] + 2 * row;
	if (y_end > coff || uv_end > view->plane_size[0] ||
	    img_end > image->data_size || img_end > v4l2r_buffer_bytes(buffer))
		return VA_STATUS_ERROR_OPERATION_FAILED;

	scratch = malloc(2 * row);
	if (!scratch)
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	yr = scratch;
	uvr = scratch + row;
	for (size_t y = 0; y < height; y++) {
		uint8_t *fy = (uint8_t *)view->map[0] + y * pitch;
		uint8_t *fc = (uint8_t *)view->map[0] + coff + y * pitch;
		uint8_t *dst = (uint8_t *)buffer->data + image->offsets[0] +
			y * image->pitches[0];
		if (!upload) {
			memcpy(yr, fy, row);
			memcpy(uvr, fc, row);
		}
		for (size_t x = 0; x < pairs; x++) {
			uint8_t *a = yr + x * 4, *b = uvr + x * 4, *c = dst + x * 8;
			if (upload) {
				memcpy(a, c, 2); memcpy(b, c + 2, 2);
				memcpy(a + 2, c + 4, 2); memcpy(b + 2, c + 6, 2);
			} else {
				memcpy(c, a, 2); memcpy(c + 2, b, 2);
				memcpy(c + 4, a + 2, 2); memcpy(c + 6, b + 2, 2);
			}
		}
		if (upload) {
			memcpy(fy, yr, row);
			memcpy(fc, uvr, row);
		}
	}
	free(scratch);
	return VA_STATUS_SUCCESS;
}


int main(void){
    enum {W=8,H=4,P=24,IH=5,IP=40};
    uint8_t frame[P*IH*2], packed[IP*H], roundtrip[P*IH*2];
    memset(frame,0xA5,sizeof(frame));memset(packed,0xCC,sizeof(packed));
    memset(roundtrip,0xA5,sizeof(roundtrip));
    for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W*2;x++){
        frame[y*P+x]=(uint8_t)(x+17*y);
        frame[P*IH+y*P+x]=(uint8_t)(200-x-17*y);
    }
    struct v4l2r_frame_view view={P,IH,1,{frame},{sizeof(frame)}};
    VAImage img={1,{IP},{0},sizeof(packed)};
    struct v4l2r_buffer b={packed,sizeof(packed)};
    assert(!image_copy_p210_y210(&view,&img,&b,W,H,false));
    for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W/2;x++){
        uint8_t expected[8];
        memcpy(expected,frame+y*P+x*4,2);
        memcpy(expected+2,frame+P*IH+y*P+x*4,2);
        memcpy(expected+4,frame+y*P+x*4+2,2);
        memcpy(expected+6,frame+P*IH+y*P+x*4+2,2);
        assert(!memcmp(expected,packed+y*IP+x*8,8));
    }
    view.map[0]=roundtrip;
    assert(!image_copy_p210_y210(&view,&img,&b,W,H,true));
    assert(!memcmp(roundtrip,frame,sizeof(frame)));
    assert(image_copy_p210_y210(&view,&img,&b,W-1,H,false));
    view.plane_size[0]=P*IH+P;
    assert(image_copy_p210_y210(&view,&img,&b,W,H,false));
    view.plane_size[0]=sizeof(frame);
    b.size=1;
    assert(image_copy_p210_y210(&view,&img,&b,W,H,false));
    puts("P210/Y210 conversion roundtrip, padding and bounds tests PASS");
}
