// [ios] The achievements' HTTPS request through NSURLSession (src/util/https.h Backend; docs/ACHIEVEMENTS.md "The network"). Thin:
// the host list, https only, the redirect rule and the password's life are the shared code's. An ephemeral session (no cookies, no
// cache, no stored credentials), the system's certificate and host name checks (nothing here can turn them off), no redirect
// followed (the delegate refuses it: the status and the Location come back to perform()), a time limit, and a body over the size
// limit is cancelled while it arrives. Blocking: called from a worker thread. Nothing is sent by installing it.
#import <Foundation/Foundation.h>

#include "ios/ios_app.h"
#include "ios/ios_update_policy.h"
#include "util/https.h"
#include "util/update_check.h"
#include "../../launcher/embed.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

@interface SAHttpsDelegate : NSObject <NSURLSessionDataDelegate>
@property(nonatomic) NSUInteger limit;
@property(nonatomic) BOOL tooLarge;
@property(nonatomic, strong) NSMutableData *body;
@property(nonatomic, strong) NSHTTPURLResponse *response;
@property(nonatomic, strong) NSError *error;
@property(nonatomic, strong) dispatch_semaphore_t done;
@end

@implementation SAHttpsDelegate
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t willPerformHTTPRedirection:(NSHTTPURLResponse *)r newRequest:(NSURLRequest *)n
 completionHandler:(void (^)(NSURLRequest *))handler {
    self.response = r;
    handler(nil); // not followed: the 3xx answer itself comes back
}
- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveResponse:(NSURLResponse *)r
 completionHandler:(void (^)(NSURLSessionResponseDisposition))handler {
    self.response = (NSHTTPURLResponse *)r;
    handler(NSURLSessionResponseAllow);
}
- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveData:(NSData *)d {
    if (self.body.length + d.length > self.limit) {
        self.tooLarge = YES;
        [t cancel];
        return;
    }
    [self.body appendData:d];
}
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didCompleteWithError:(NSError *)e {
    self.error = e;
    dispatch_semaphore_signal(self.done);
}
@end

namespace
{
    sa_https::Response request(const sa_https::Request &q, const std::atomic<bool> *cancel)
    {
        sa_https::Response out;
        @autoreleasepool {
            NSURL *url = [NSURL URLWithString:@(q.url.c_str())];
            if (!url) {
                out.error = sa_https::Error::BadUrl;
                return out;
            }
            NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
            req.HTTPMethod = @(q.method.c_str());
            req.timeoutInterval = q.timeoutSeconds;
            req.cachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
            req.HTTPShouldHandleCookies = NO;
            [req setValue:@(q.userAgent.c_str()) forHTTPHeaderField:@"User-Agent"];
            if (!q.accept.empty())
                [req setValue:@(q.accept.c_str()) forHTTPHeaderField:@"Accept"];
            if (!q.formBody.empty()) {
                req.HTTPBody = [NSData dataWithBytes:q.formBody.data() length:q.formBody.size()];
                [req setValue:@"application/x-www-form-urlencoded" forHTTPHeaderField:@"Content-Type"];
            }
            NSURLSessionConfiguration *cfg = NSURLSessionConfiguration.ephemeralSessionConfiguration; // no cookies, cache or credentials kept
            cfg.timeoutIntervalForRequest = q.timeoutSeconds;
            cfg.timeoutIntervalForResource = q.timeoutSeconds;
            cfg.TLSMinimumSupportedProtocolVersion = tls_protocol_version_TLSv12;
            SAHttpsDelegate *d = [SAHttpsDelegate new];
            d.limit = q.maxBytes;
            d.body = [NSMutableData data];
            d.done = dispatch_semaphore_create(0);
            NSURLSession *session = [NSURLSession sessionWithConfiguration:cfg delegate:d delegateQueue:nil];
            NSURLSessionDataTask *task = [session dataTaskWithRequest:req];
            [task resume];
            while (dispatch_semaphore_wait(d.done, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC)) != 0) {
                if (cancel && cancel->load()) {
                    [task cancel];
                    [session invalidateAndCancel];
                    out.error = sa_https::Error::Cancelled;
                    return out;
                }
            }
            [session finishTasksAndInvalidate];
            if (d.tooLarge) {
                out.error = sa_https::Error::TooLarge;
            } else if (d.response && (d.error == nil || d.response.statusCode >= 300)) {
                out.status = static_cast<int>(d.response.statusCode);
                NSString *loc = d.response.allHeaderFields[@"Location"] ?: d.response.allHeaderFields[@"location"];
                if (loc)
                    out.location = loc.UTF8String;
                out.body.assign(static_cast<const char *>(d.body.bytes), d.body.length);
            } else if (d.error) {
                switch (d.error.code) {
                case NSURLErrorTimedOut: out.error = sa_https::Error::Timeout; break;
                case NSURLErrorServerCertificateUntrusted: case NSURLErrorServerCertificateHasBadDate:
                case NSURLErrorServerCertificateHasUnknownRoot: case NSURLErrorServerCertificateNotYetValid:
                case NSURLErrorSecureConnectionFailed: case NSURLErrorClientCertificateRejected:
                    out.error = sa_https::Error::Tls; break;
                case NSURLErrorCancelled: out.error = sa_https::Error::Cancelled; break;
                case NSURLErrorNotConnectedToInternet: case NSURLErrorCannotFindHost: case NSURLErrorCannotConnectToHost:
                case NSURLErrorNetworkConnectionLost: case NSURLErrorDNSLookupFailed:
                    out.error = sa_https::Error::NoNetwork; break;
                default: out.error = sa_https::Error::Failed; break;
                }
            } else {
                out.error = sa_https::Error::Failed;
            }
        }
        return out;
    }
}

namespace sa_ios
{
    void installAchievementsHttps() { sa_https::setTransport(request); }
}

// The launcher is linked as a sealed library. This bridge shares the native transport without sharing its globals.
// Only the published-release endpoints for the supported apps are accepted.
extern "C" int sa_ios_update_get(void *, const char *url, char *body, size_t capacity, size_t *size)
{
    if (size)
        *size = 0;
    if (!url || !body || !size || capacity < SA_LAUNCHER_UPDATE_BYTES)
        return 0;
    if (!sa_ios::updateEndpointAllowed(url))
        return 0;
    sa_https::Request q;
    q.url = url;
    q.allowHosts = {"api.github.com"};
    q.userAgent = update::kUserAgent;
    q.accept = std::string_view(url) == update::kAnnouncements ? update::kAnnouncementAccept : "application/vnd.github+json";
    q.timeoutSeconds = update::kTimeoutSeconds;
    q.maxBytes = SA_LAUNCHER_UPDATE_BYTES;
    if (!sa_https::urlPermitted(q.url, q))
        return 0;
    const sa_https::Response answer = request(q, nullptr); // redirects are refused by the NSURLSession delegate
    if (answer.error != sa_https::Error::None || answer.body.size() > capacity)
        return 0;
    std::memcpy(body, answer.body.data(), answer.body.size());
    *size = answer.body.size();
    return answer.status;
}
