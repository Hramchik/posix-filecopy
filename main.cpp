#include <iostream>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cerrno>
#include <cstdint>

enum class ErrorCode : int
{
    SUCCESS = 0,
    SUCCESS_ARGUMENT = 1,
    ARGUMENT_ERROR = 2,
    OPEN_ERROR = 3,
    READ_ERROR = 4,
    WRITE_ERROR = 6,
    CLOSE_ERROR = 7,

    // file exist
    FILE_EXISTS = 8,
    FILE_NOT_EXISTS = 9,
    FILE_NOT_ACCESS = 10,
    UNKNOWN_ERROR = 11,
    IS_SAME_FILE = 12,
    FAILED_TO_START_WRITING = 13,
};

ErrorCode ArgumentCount(int argc)
{
    if (argc != 3)
    {
        return ErrorCode::ARGUMENT_ERROR;
    }

    return ErrorCode::SUCCESS_ARGUMENT;
}

ErrorCode file_exists(const char* path)
{
    struct stat info{};
    int status = stat(path, &info);

    if (status == 0)
    {
        return ErrorCode::FILE_EXISTS;
    }
    if (status == -1)
    {
        switch (errno)
        {
        case ENOENT:
            return ErrorCode::FILE_NOT_EXISTS;
        case EACCES:
            return ErrorCode::FILE_NOT_ACCESS;
        default:
            return ErrorCode::UNKNOWN_ERROR;
        }
    }
    return ErrorCode::UNKNOWN_ERROR;
}

int main(int argc, char *argv[])
{
    ErrorCode status = ArgumentCount(argc);

    int error_src = 0;
    int error_dst = 0;

    switch (status)
    {
    case ErrorCode::SUCCESS_ARGUMENT:
        {
            ErrorCode file_status = file_exists(argv[2]);

            int fd_src = open(argv[1], O_RDONLY);
            if (fd_src == -1) {
                std::cerr << "Error opening file " << argv[1] << std::endl;
                status = ErrorCode::OPEN_ERROR;
                break;
            }
            switch (file_status)
            {
            case ErrorCode::FILE_NOT_ACCESS:
                std::cerr << "File not access, canceling coping...\n";
                status = ErrorCode::FILE_NOT_ACCESS;
                close(fd_src);
                return static_cast<int>(status);
            case ErrorCode::FILE_NOT_EXISTS:
                break;
            case ErrorCode::UNKNOWN_ERROR:
                std::cerr << "Unknown error... Canceling coping\n";
                status = ErrorCode::UNKNOWN_ERROR;
                close(fd_src);
                return static_cast<int>(status);
            case ErrorCode::FILE_EXISTS:
                break;
            }

            struct stat src_info{};
            struct stat dst_info{};
            struct stat dst_info_apply{};

            bool rewrite = false;
            int fd_dst = open(argv[2],O_WRONLY | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
            if (fd_dst == -1 && errno == EEXIST)
            {
                int stat_dst = stat(argv[2], &dst_info_apply);
                if (stat_dst == -1)
                {
                    std::cerr << "Error getting file metadata " << argv[2] << " " << errno << std::endl;
                    status = ErrorCode::FAILED_TO_START_WRITING;
                    close(fd_src);
                    break;
                }
                std::cout << "Are you sure you want to overwrite the file? y/N: ";
                std::string input;
                std::getline(std::cin, input);
                if (input != "y" && input != "Y" )
                {
                    std::cout << "Canceled operation\n";
                    status = ErrorCode::FILE_EXISTS;
                    close(fd_src);
                    break;
                }
                rewrite = true;
                fd_dst = open(argv[2],O_WRONLY, S_IRUSR | S_IWUSR);
            }
            if (fd_dst == -1)
            {
                std::cerr << "Error opening file " << argv[2] << std::endl;
                status = ErrorCode::OPEN_ERROR;
                close(fd_src);
                break;
            }
            int status_dst = fstat(fd_dst, &dst_info);
            int dst_stat_error = errno;
            int status_src = fstat(fd_src, &src_info);
            int src_stat_error = errno;
            if (status_src == -1 || status_dst == -1)
            {
                if (status_src == -1)
                {
                    std::cerr << "Error getting file metadata " << argv[1] << " " << src_stat_error << std::endl;
                }
                if (status_dst == -1)
                {
                    std::cerr << "Error getting file metadata " << argv[2] << " " << dst_stat_error << std::endl;
                }
                status = ErrorCode::FAILED_TO_START_WRITING;
                close(fd_src);
                close(fd_dst);
                break;
            }
            if (src_info.st_ino == dst_info.st_ino && src_info.st_dev == dst_info.st_dev)
            {
                status = ErrorCode::IS_SAME_FILE;
                close(fd_src);
                close(fd_dst);
                break;
            }
            if (rewrite) {
                if (dst_info_apply.st_ino != dst_info.st_ino || dst_info_apply.st_dev != dst_info.st_dev)
                {
                    std::cerr << "Destination file changed during confirmation. Copy operation canceled.\n";
                    status = ErrorCode::FAILED_TO_START_WRITING;
                    close(fd_src);
                    close(fd_dst);
                    break;
                }
            }

            int status_trunc = 0;
            int trunc_stat_error = 0;

            if (S_ISREG(dst_info.st_mode))
            {
                status_trunc = ftruncate(fd_dst, 0);
                trunc_stat_error = errno;
            }

            if (status_trunc == -1)
            {
                std::cerr << "Error truncating file " << argv[2] << " " << trunc_stat_error << std::endl;
                status = ErrorCode::FAILED_TO_START_WRITING;
                close(fd_src);
                close(fd_dst);
                break;
            }

            const uint32_t buffer_size = 65536;
            char buffer[buffer_size];
            ssize_t bytes_read = 0;
            while (true)
            {
                bytes_read = read(fd_src, buffer, buffer_size);
                if (bytes_read == -1)
                {
                    while (bytes_read == -1 && errno == EINTR)
                    {
                        bytes_read = read(fd_src, buffer, buffer_size);
                    }
                }
                if (bytes_read < 0)
                {
                    std::cerr << "Error reading file " << argv[1] << std::endl;
                    status = ErrorCode::READ_ERROR;
                    break;
                }
                if (bytes_read == 0)
                {
                    status = ErrorCode::SUCCESS;
                    break;
                }

                ssize_t writen = 0;
                ssize_t rewritten = writen;
                while (writen < bytes_read)
                {
                    rewritten = write(fd_dst, buffer + writen, bytes_read - writen);
                    if (rewritten == -1)
                    {
                        while (rewritten == -1 && errno == EINTR)
                        {
                            rewritten = write(fd_dst, buffer + writen, bytes_read - writen);
                        }
                    }
                    if (rewritten <= 0)
                    {
                        std::cerr << "Error writing file " << argv[2] << std::endl;
                        status = ErrorCode::WRITE_ERROR;
                        break;
                    }
                    writen += rewritten;
                }
                if (status == ErrorCode::WRITE_ERROR)
                {
                    break;
                }
            }

            int close_src = close(fd_src);
            if (close_src == -1)
            {
                error_src = errno;
            }
            int close_dst = close(fd_dst);
            if (close_dst == -1)
            {
                error_dst = errno;
            }

            if (close_src == -1 || close_dst == -1)
            {
                std::cerr << "Close error, try again...\n";
                if (status == ErrorCode::SUCCESS)
                {
                    status = ErrorCode::CLOSE_ERROR;
                } else
                {
                    status = status;
                }
            }
            if (status == ErrorCode::SUCCESS)
            {
                std::cout << "Coping successfully!\n";
            }
            break;
        }
    case ErrorCode::ARGUMENT_ERROR:
        std::cerr << "Argument error! Use ./FileCopy a.txt b.txt\n";
        break;
    default:
        std::cerr << "Unknown error! Use ./FileCopy a.txt b.txt\n";
        break;
    }

    return static_cast<int>(status);
}