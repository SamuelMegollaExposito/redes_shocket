//****************************************************************************
//                         REDES Y SISTEMAS DISTRIBUIDOS
//                      
//                     2º de grado de Ingeniería Informática
//                       
//              This class processes an FTP transaction.
// 
//****************************************************************************
//xd


#include <cstring>
#include <cstdarg>
#include <cstdio>
#include <cerrno>
#include <netdb.h>

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pwd.h>
#include <grp.h>
#include <time.h>
#include <locale.h>
#include <langinfo.h>
#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h> 
#include <iostream>
#include <dirent.h>

#include "common.h"

#include "ClientConnection.h"
#include "FTPServer.cpp"




ClientConnection::ClientConnection(int s) {
    int sock = (int)(s);
  
    char buffer[MAX_BUFF];

    control_socket = s;
    // Check the Linux man pages to know what fdopen does.
    fd = fdopen(s, "a+");
    if (fd == NULL){
	std::cout << "Connection closed" << std::endl;

	fclose(fd);
	close(control_socket);
	ok = false;
	return ;
    }
    
    ok = true;
    data_socket = -1;
    parar = false;
   
  
  
};


ClientConnection::~ClientConnection() {
 	fclose(fd);
	close(control_socket); 
  
}


int connect_TCP( uint32_t address,  uint16_t  port) {
     // Implement your code to define a socket here
     
     struct sockaddr_in sin;
     struct hostent *hent;
     int s;

     memset(&sin, 0, sizeof(sin));
     sin.sin_family = AF_INET;
     sin.sin_port = htons(port);

     memcpy(&sin.sin_addr, &address, sizeof(address));

     s = socket(AF_INET, SOCK_STREAM, 0);

     if(s < 0){
        errexit("No se puede crear el socket: %s\n", strerror(errno));
     }

     if(connect(s, (struct sockaddr *)&sin, sizeof(sin)) < 0){
        errexit("No se puede conectar con %d: %s\b", address, strerror(errno));
     }

    return s; // You must return the socket descriptor.

}


void ClientConnection::stop() {
    close(data_socket);
    close(control_socket);
    parar = true;
  
}





    
#define COMMAND(cmd) strcmp(command, cmd)==0

// This method processes the requests.
// Here you should implement the actions related to the FTP commands.
// See the example for the USER command.
// If you think that you have to add other commands feel free to do so. You 
// are allowed to add auxiliary methods if necessary.

void ClientConnection::WaitForRequests() {
    if (!ok) {
	 return;
    }
    
    fprintf(fd, "220 Service ready\n");
  
    while(!parar) {

      fscanf(fd, "%s", command);
      if (COMMAND("USER")) {
	    fscanf(fd, "%s", arg);
	    fprintf(fd, "331 User name ok, need password\n");
      }
      else if (COMMAND("PWD")) {
	   /**Codigo implementado*/
       fprintf(fd, "257 \".\" created\n");
       fflush(fd);
      }
      else if (COMMAND("PASS")) {
        fscanf(fd, "%s", arg);
        if(strcmp(arg,"1234") == 0){
            fprintf(fd, "230 User logged in\n");
        }
        else{
            fprintf(fd, "530 Not logged in.\n");
            parar = true;
        }
	   
      }
      else if (COMMAND("PORT")) {
	  // To be implemented by students
      int h1,h2,h3,h4,p1,p2;

      fscanf(fd, "%d,%d,%d,%d,%d,%d", &h1,&h2,&h3,&h4,&p1,&p2);
      printf("(%d,%d,%d,%d,%d,%d)", h1,h2,h3,h4,p1,p2);

      uint32_t address = h4 << 24 | h3 << 16 | h2 << 8 | h1;
      uint16_t port = p1 << 8 | p2;

      data_socket = connect_TCP(address, port);

      fprintf(fd, "200 Command okay\n");
      fflush(fd);
      }

      else if (COMMAND("PASV")) {
	  // To be implemented by students

      int s = define_socket_TCP(0);

      struct sockaddr_in addr;
      socklen_t len = sizeof(addr);

      int result = getsockname(s,(struct sockaddr*)&addr,&len);

      uint16_t pp = addr.sin_port;
      int p1 = pp >> 8;
      int p2 = pp & 0xFF;

      if(result < 0){
        fprintf(fd, "227 Entering Passive Mode (127,0,0,1,%d,%d)\n", p2, p1);

        len = sizeof(addr);
        fflush(fd);
        return;
      }
      data_socket = result;
      }

      else if (COMMAND("STOR") ) {
          // To be implemented by students
          fscanf(fd,"%s", arg);

          fprintf(fd,"150");
          fflush(fd);
          FILE *f = fopen(arg,"wb+");

          if( f == NULL){
            fprintf(fd, "125");
            char *buffer[MAX_BUFF];

            fflush(fd);

            while(1){
              int b = recv(data_socket,buffer,MAX_BUFF,0);
              fwrite(buffer,1,b,f);
              if(b != MAX_BUFF){
                break;
              }
            }

            fprintf(fd, "226");
            fflush(fd);
            fclose(f);
            close(data_socket);
            fflush(fd);
          }
            
          }
          else if (COMMAND("RETR")) {
        // To be implemented by students
        fscanf(fd,"%s", arg);
        FILE *f = fopen(arg,"r");

        if(f !=NULL){
          fprintf(fd,"125");
          fflush(fd);
          char *buffer[MAX_BUFF];

          while(1){
            int b = fread(buffer,1,MAX_BUFF,f);

            send(data_socket,buffer,b,0);
            if(b != MAX_BUFF){
              break;
            }
          }
          fprintf(fd,"226");
          fflush(fd);

          fclose(f);
          close(data_socket);
        }
        else{
          fprintf(fd,"425");
          fflush(fd);
          close(data_socket);
        }
      }

      else if (COMMAND("LIST")) {
	   // To be implemented by students	
        int pipefd[2];
        int res = pipe(pipefd);

        pid_t pid = fork();

        char buffer[1024];

        if(pid == 0){ //proceso hijo

          int result = dup2(pipefd[1], STDOUT_FILENO);
          int result2 = dup2(pipefd[1], STDERR_FILENO);
          if(result < 0 || result2 <0){
            return;
          }
          close(pipefd[1]);
          close(pipefd[0]);

          char* const args[2] = {(char*)"ls",(char*)"-1"};

          execvp(args[0],args);
        }
        else if(pid > 0){ //proceso padre
          read(pipefd[0],buffer,1023);
          fprintf(fd,"%s",buffer);
          fflush(fd);
          WaitForRequests(); //***
        }

        fprintf(fd,"250");
        fflush(fd);
      }
      else if (COMMAND("SYST")) {
           fprintf(fd, "215 UNIX Type: L8.\n");   
      }

      else if (COMMAND("TYPE")) {
	  fscanf(fd, "%s", arg);
	  fprintf(fd, "200 OK\n");   
      }
     
      else if (COMMAND("QUIT")) {
        fprintf(fd, "221 Service closing control connection. Logged out if appropriate.\n");
        close(data_socket);	
        parar=true;
        break;
      }
  
      else  {
	    fprintf(fd, "502 Command not implemented.\n"); fflush(fd);
	    printf("Comando : %s %s\n", command, arg);
	    printf("Error interno del servidor\n");
	
      }
      
    }
    
    fclose(fd);

    
    return;
  
};
