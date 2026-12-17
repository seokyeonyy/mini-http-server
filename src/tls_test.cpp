#include "tls.h"
#include <iostream>

int main (int argc, char** argv)
{
    const std::string cert=argc>1 ? argv[1]: "cert.pem";
    const std::string key=argc>2 ? argv[2]:"key.pem";
    try{
        tls::TlsContext ctx(cert, key);
        std::cout<<"OK: TlsContext created\n";
    }catch (const tls::TlsError& e){
        std::cerr << "FAIL: "<<e.what()<<'\n';
        return 1;
    }
    return 0;
}