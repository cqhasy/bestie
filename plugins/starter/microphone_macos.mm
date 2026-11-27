#include <functional>

#import <AVFoundation/AVFoundation.h>
#import <dispatch/dispatch.h>

namespace bestie::starter::detail {

void requestMacMicrophone(std::function<void(bool)> completed) {
    // Ask the OS directly, like the Ajiao prototype. Does not activate a device.
    // Existing Allowed/Denied decisions are returned without presenting another prompt.
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) {
        dispatch_async(dispatch_get_main_queue(), ^{ completed(granted == YES); });
    }];
}

} // namespace bestie::starter::detail
