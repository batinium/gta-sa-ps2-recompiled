// Compiles MSL files with the OS's Metal compiler, as the Metal RHI backend does at run time (src/rhi/metal/rhi_metal.mm
// `function`: Metal 3.0, safe math, the entry point `sa_main`). tools/shaderc.py builds and runs it (docs/SHADERS.md).
//
//     msl_check FILE.metal ...      exit 0 when every file compiles and has sa_main; the compiler's message otherwise
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>

int main(int argc, char **argv)
{
    @autoreleasepool
    {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device)
        {
            fprintf(stderr, "msl_check: no Metal device\n");
            return 2;
        }
        int failed = 0;
        for (int i = 1; i < argc; ++i)
        {
            NSError *error = nil;
            NSString *source = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[i]]
                                                         encoding:NSUTF8StringEncoding
                                                            error:&error];
            if (!source)
            {
                fprintf(stderr, "%s: unreadable\n", argv[i]);
                failed = 1;
                continue;
            }
            MTLCompileOptions *options = [MTLCompileOptions new];
            if (@available(macOS 15.0, *))
                options.mathMode = MTLMathModeSafe;
            else
            {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                options.fastMathEnabled = NO;
#pragma clang diagnostic pop
            }
            options.languageVersion = MTLLanguageVersion3_0;
            id<MTLLibrary> library = [device newLibraryWithSource:source options:options error:&error];
            id<MTLFunction> fn = library ? [library newFunctionWithName:@"sa_main"] : nil;
            if (!fn)
            {
                fprintf(stderr, "%s: %s\n", argv[i], error ? [[error localizedDescription] UTF8String] : "no sa_main");
                failed = 1;
            }
        }
        return failed;
    }
}
